#include "app.h"
#include "wav.h"
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <stdatomic.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lvgl_port.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "sdkconfig.h"
#include "driver/jpeg_encode.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#if !defined(CONFIG_ESP32P4_SELECTS_REV_LESS_V3)
#error "DHE04107D V1.1 requires the pre-3.0 ESP32-P4 silicon target"
#endif

#define W 1024
#define H 600
#define LCD_BITS_PER_PIXEL 24
#define LCD_BYTES_PER_PIXEL 3
#define LCD_BACKLIGHT_PWM_GPIO GPIO_NUM_31
#define LCD_BACKLIGHT_FREQ_HZ 30000
#define TOUCH_SDA GPIO_NUM_45
#define TOUCH_SCL GPIO_NUM_46
#define TOUCH_RST GPIO_NUM_40
#define TOUCH_INT GPIO_NUM_42

_Static_assert(LV_COLOR_DEPTH == 24, "Hector RGB888 display path requires LV_COLOR_DEPTH=24");

static const char *TAG = "P4-V1.1";
static i2c_master_bus_handle_t bus;
static esp_ldo_channel_handle_t ldo, ldo4;
static esp_lcd_panel_handle_t panel_handle;
static esp_lcd_panel_io_handle_t dbi_handle;
static esp_lcd_dsi_bus_handle_t dsi_handle;
static lv_display_t *display_handle;

/*
 * LVGL 9.2.2 sizes its built-in TLSF allocator from LV_MEM_SIZE. With the
 * project's deliberately small 64 KiB internal arena, one call to
 * lv_mem_add_pool() cannot register a multi-megabyte block. The maximum
 * accepted pool is roughly LV_MEM_SIZE plus allocator overhead.
 *
 * Keep the small internal arena for early boot and ESP-Hosted, then extend
 * LVGL with independent 64 KiB PSRAM pools. This is the same allocation
 * pattern used by established ESP32-P4 projects and lets LVGL satisfy many
 * normal widget/style allocations without requiring one huge TLSF block.
 */
#define LVGL_PSRAM_TOTAL_BYTES (2U * 1024U * 1024U)
#define LVGL_PSRAM_CHUNK_BYTES (64U * 1024U)
#define LVGL_PSRAM_POOL_COUNT (LVGL_PSRAM_TOTAL_BYTES / LVGL_PSRAM_CHUNK_BYTES)
#define LVGL_PROBE_BLOCK_BYTES (24U * 1024U)
#define LVGL_PROBE_BLOCK_COUNT 24U

_Static_assert(LVGL_PSRAM_CHUNK_BYTES <= LV_MEM_SIZE,
               "LVGL PSRAM chunks must not exceed the built-in TLSF pool limit");
_Static_assert((LVGL_PSRAM_TOTAL_BYTES % LVGL_PSRAM_CHUNK_BYTES) == 0,
               "LVGL PSRAM target must contain whole TLSF pools");

static void *lvgl_psram_pools[LVGL_PSRAM_POOL_COUNT];
static unsigned lvgl_psram_pool_count;
static esp_lcd_panel_io_handle_t touch_io_handle;
static esp_lcd_touch_handle_t touch_handle;
static lv_indev_t *touch_indev;
static esp_lcd_touch_io_gt911_config_t gt911_driver_config;
static SemaphoreHandle_t audio_lock;
static i2s_chan_handle_t tx, rx;
static bool backlight_ready = false, audio_ready = false, video_ready = false;
static atomic_int volume = 55;
static atomic_bool voice_stop_requested = false, voice_playing = false;
static atomic_int camera_brightness = 50, camera_contrast = 50, camera_saturation = 50;
static atomic_bool camera_hflip = false, camera_vflip = false;

static esp_err_t backlight_init(void)
{
    // The verified Elecrow V1.x display code controls only GPIO31.
    // GPIO29 is left untouched because its optional power-switch path is not
    // populated consistently across board revisions.
    const gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1ULL << LCD_BACKLIGHT_PWM_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = false,
        .pull_down_en = false,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&gpio_cfg), TAG, "backlight GPIO");
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_BACKLIGHT_PWM_GPIO, 0), TAG, "backlight off");

    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_11_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = LCD_BACKLIGHT_FREQ_HZ,
        .clk_cfg = LEDC_USE_PLL_DIV_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");

    const ledc_channel_config_t channel = {
        .gpio_num = LCD_BACKLIGHT_PWM_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "backlight channel");
    backlight_ready = true;
    return ESP_OK;
}

void board_brightness(int percent)
{
    if (!backlight_ready) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t duty = percent == 0 ? 0U : (uint32_t)percent * 18U + 200U;
    if (duty > 2047U) duty = 2047U;
    if (ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty) == ESP_OK) {
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
}

void board_volume(int percent)
{
    atomic_store(&volume, percent < 0 ? 0 : percent > 100 ? 100 : percent);
}

bool board_audio_ready(void)
{
    return audio_ready;
}

// LVGL 9.2.2 uses a separate 64 KiB TLSF arena by default. Extend it with
// multiple 64 KiB PSRAM pools instead of one unsupported 2 MiB pool.
static esp_err_t display_lvgl_memory_init(void)
{
    if (!lvgl_port_lock(1000)) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_ERR_NO_MEM;

    if (LVGL_PSRAM_CHUNK_BYTES > LV_MEM_SIZE) {
        ESP_LOGE(TAG, "LVGL pool chunk (%u) exceeds LV_MEM_SIZE (%u)",
                 (unsigned)LVGL_PSRAM_CHUNK_BYTES, (unsigned)LV_MEM_SIZE);
        goto done;
    }

    lvgl_psram_pool_count = 0;
    for (unsigned i = 0; i < LVGL_PSRAM_POOL_COUNT; ++i) {
        void *pool = heap_caps_aligned_alloc(64, LVGL_PSRAM_CHUNK_BYTES,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!pool) {
            ESP_LOGE(TAG, "LVGL: PSRAM allocation failed at pool %u/%u",
                     i + 1U, (unsigned)LVGL_PSRAM_POOL_COUNT);
            break;
        }
        if (!lv_mem_add_pool(pool, LVGL_PSRAM_CHUNK_BYTES)) {
            heap_caps_free(pool);
            ESP_LOGE(TAG, "LVGL: registration failed at pool %u/%u",
                     i + 1U, (unsigned)LVGL_PSRAM_POOL_COUNT);
            break;
        }
        // Once registered, backing storage belongs to LVGL until reboot.
        lvgl_psram_pools[lvgl_psram_pool_count++] = pool;
    }

    const size_t added_bytes = (size_t)lvgl_psram_pool_count * LVGL_PSRAM_CHUNK_BYTES;
    if (added_bytes < 1024U * 1024U) {
        ESP_LOGE(TAG, "LVGL: only %u KiB of PSRAM pools registered; at least 1024 KiB required",
                 (unsigned)(added_bytes / 1024U));
        goto done;
    }

    lv_mem_monitor_t monitor;
    lv_mem_monitor(&monitor);
    ESP_LOGI(TAG, "LVGL PSRAM pools: %u x %u KiB (%u KiB added); total=%u free=%u largest=%u",
             lvgl_psram_pool_count,
             (unsigned)(LVGL_PSRAM_CHUNK_BYTES / 1024U),
             (unsigned)(added_bytes / 1024U),
             (unsigned)monitor.total_size, (unsigned)monitor.free_size,
             (unsigned)monitor.free_biggest_size);
    if (monitor.free_size < 768U * 1024U || monitor.free_biggest_size < 48U * 1024U) {
        ESP_LOGE(TAG, "LVGL: expanded allocator is smaller than required");
        goto done;
    }

    // Test several independent pools. A single 256 KiB allocation is invalid
    // by design with a 64 KiB TLSF pool limit, while normal LVGL objects are
    // much smaller and can be distributed across the registered pools.
    uint8_t *probe[LVGL_PROBE_BLOCK_COUNT] = {0};
    bool passed = true;
    unsigned allocated = 0;
    for (; allocated < LVGL_PROBE_BLOCK_COUNT; ++allocated) {
        probe[allocated] = lv_malloc(LVGL_PROBE_BLOCK_BYTES);
        if (!probe[allocated]) {
            passed = false;
            break;
        }
        memset(probe[allocated], (int)(0x30U + allocated), LVGL_PROBE_BLOCK_BYTES);
        probe[allocated][0] = (uint8_t)allocated;
        probe[allocated][LVGL_PROBE_BLOCK_BYTES - 1U] = (uint8_t)(0xA5U ^ allocated);
    }
    for (unsigned i = 0; i < allocated; ++i) {
        if (probe[i][0] != (uint8_t)i ||
            probe[i][LVGL_PROBE_BLOCK_BYTES - 1U] != (uint8_t)(0xA5U ^ i)) {
            passed = false;
        }
    }
    for (unsigned i = 0; i < allocated; ++i) {
        lv_free(probe[i]);
    }
    if (!passed || lv_mem_test() != LV_RESULT_OK) {
        ESP_LOGE(TAG, "LVGL: allocator self-check failed");
        result = ESP_FAIL;
        goto done;
    }
    ESP_LOGI(TAG, "LVGL allocator self-check OK (%u x %u KiB allocations, TLSF integrity)",
             allocated, (unsigned)(LVGL_PROBE_BLOCK_BYTES / 1024U));
    result = ESP_OK;
done:
    lvgl_port_unlock();
    return result;
}

esp_err_t board_display_init(void)
{
    ESP_LOGI(TAG, "Display stage 1/5: power and backlight controller");

    // Keep both speaker amplifiers muted during early boot.
    gpio_set_direction(GPIO_NUM_30, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_30, 1);
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight init");
    // Illuminate the panel immediately. If a later MIPI or LVGL stage fails,
    // the screen remains visibly powered instead of looking completely dead.
    board_brightness(20);

    ESP_LOGI(TAG, "Display stage 2/5: LDO3 2.5 V and LDO4 3.3 V");
    const esp_ldo_channel_config_t pwr3 = {.chan_id = 3, .voltage_mv = 2500};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&pwr3, &ldo), TAG, "MIPI LDO3");
    const esp_ldo_channel_config_t pwr4 = {.chan_id = 4, .voltage_mv = 3300};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&pwr4, &ldo4), TAG, "3.3 V LDO4");
    vTaskDelay(pdMS_TO_TICKS(100));

    ESP_LOGI(TAG, "Display stage 3/5: 2-lane MIPI DSI at 900 Mbps");
    const esp_lcd_dsi_bus_config_t dsi_cfg = {
        .bus_id = 0,
        .num_data_lanes = 2,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = 900,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&dsi_cfg, &dsi_handle), TAG, "DSI bus");

    const esp_lcd_dbi_io_config_t dbi_cfg = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(dsi_handle, &dbi_cfg, &dbi_handle), TAG, "DBI IO");

    ESP_LOGI(TAG, "Display stage 4/5: EK79007 1024x600 RGB888 at 51 MHz");
    const esp_lcd_dpi_panel_config_t dpi_cfg = {
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = 51,
        .virtual_channel = 0,
        .pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB888,
        .num_fbs = 1,
        .video_timing = {
            .h_size = W,
            .v_size = H,
            .hsync_back_porch = 160,
            .hsync_pulse_width = 70,
            .hsync_front_porch = 160,
            .vsync_back_porch = 23,
            .vsync_pulse_width = 10,
            .vsync_front_porch = 12,
        },
        .flags.use_dma2d = true,
    };
    const ek79007_vendor_config_t vendor_cfg = {
        .mipi_config = {
            .dsi_bus = dsi_handle,
            .dpi_config = &dpi_cfg,
        },
    };
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = LCD_BITS_PER_PIXEL,
        .vendor_config = (void *)&vendor_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(dbi_handle, &panel_cfg, &panel_handle), TAG, "EK79007 create");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_handle), TAG, "EK79007 reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_handle), TAG, "EK79007 init");
    // EK79007 2.0.1 does not implement the optional disp_on_off callback.
    // Elecrow's V1.1 BSP starts the DPI panel with panel_init alone.
    // Backlight power remains independently controlled by GPIO31 PWM.
    ESP_LOGI(TAG, "EK79007 panel init OK; DPI video path started");
    const uint32_t dma_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "Before LVGL: internal DMA free=%u largest=%u, PSRAM free=%u",
             (unsigned)heap_caps_get_free_size(dma_caps),
             (unsigned)heap_caps_get_largest_free_block(dma_caps),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));

    ESP_LOGI(TAG, "Display stage 5/5: native RGB888, DMA2D partial rendering");
    lvgl_port_cfg_t lv_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    lv_cfg.task_priority = configMAX_PRIORITIES - 4;
    lv_cfg.task_stack = 16 * 1024;
    lv_cfg.task_affinity = -1;
    lv_cfg.task_max_sleep_ms = 10;
    lv_cfg.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lv_cfg), TAG, "LVGL port");
    ESP_RETURN_ON_ERROR(display_lvgl_memory_init(), TAG, "LVGL PSRAM allocator");

    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = dbi_handle,
        .panel_handle = panel_handle,
        .control_handle = panel_handle,
        // V1.1 BSP-style path: one scanout framebuffer, separate LVGL
        // draw buffers, DMA2D copies. RGB888 avoids the panel-side spatial
        // dithering that can look like a fabric pattern on flat RGB565 colors.
        // Size is in pixels (40 scanlines).
        .buffer_size = W * 40,
        .double_buffer = true,
        .hres = W,
        .vres = H,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB888,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = false,
            .buff_spiram = true,
            .sw_rotate = true,
            .swap_bytes = false,
            .full_refresh = false,
            .direct_mode = false,
        },
    };
    const lvgl_port_display_dsi_cfg_t dsi_display_cfg = {
        .flags = {.avoid_tearing = false},
    };
    display_handle = lvgl_port_add_disp_dsi(&display_cfg, &dsi_display_cfg);
    if (!display_handle) return ESP_ERR_NO_MEM;
    lv_display_set_default(display_handle);
    ESP_LOGI(TAG, "Display and LVGL ready: one DPI framebuffer, 2 x %u-byte RGB888 draw buffers, DMA2D", (unsigned)(W * 40 * LCD_BYTES_PER_PIXEL));
    return ESP_OK;
}

static void touch_cleanup(void)
{
    // No LVGL input handle exists until lvgl_port_add_touch succeeds.
    if (touch_handle) {
        esp_lcd_touch_del(touch_handle);
        touch_handle = NULL;
    }
    if (touch_io_handle) {
        esp_lcd_panel_io_del(touch_io_handle);
        touch_io_handle = NULL;
    }
}

static esp_err_t touch_try_address(uint8_t address)
{
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io_cfg.dev_addr = address;
    io_cfg.scl_speed_hz = 400000;

    esp_err_t err = esp_lcd_new_panel_io_i2c(bus, &io_cfg, &touch_io_handle);
    if (err != ESP_OK) return err;

    gt911_driver_config.dev_addr = address;
    const esp_lcd_touch_config_t touch_cfg = {
        .x_max = W,
        .y_max = H,
        .rst_gpio_num = TOUCH_RST,
        .int_gpio_num = TOUCH_INT,
        .levels = {.reset = 0, .interrupt = 0},
        .flags = {.swap_xy = false, .mirror_x = false, .mirror_y = false},
        .driver_data = &gt911_driver_config,
    };
    err = esp_lcd_touch_new_i2c_gt911(touch_io_handle, &touch_cfg, &touch_handle);
    if (err != ESP_OK) {
        touch_cleanup();
        return err;
    }


    const lvgl_port_touch_cfg_t lv_touch_cfg = {
        .disp = display_handle,
        .handle = touch_handle,
    };
    touch_indev = lvgl_port_add_touch(&lv_touch_cfg);
    if (!touch_indev) {
        touch_cleanup();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "GT911 touch ready at I2C address 0x%02X", address);
    return ESP_OK;
}

esp_err_t board_touch_init(void)
{
    if (!display_handle) return ESP_ERR_INVALID_STATE;
    if (touch_indev) return ESP_OK;

    if (!bus) {
        const i2c_master_bus_config_t i2c_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = TOUCH_SDA,
            .scl_io_num = TOUCH_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c_cfg, &bus), TAG, "touch I2C bus");
    }

    esp_err_t err = touch_try_address(ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS);
    if (err == ESP_OK) return ESP_OK;
    ESP_LOGW(TAG, "GT911 did not initialize at 0x%02X: %s; trying 0x%02X",
             ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, esp_err_to_name(err),
             ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP);
    touch_cleanup();
    vTaskDelay(pdMS_TO_TICKS(30));

    err = touch_try_address(ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GT911 unavailable at both supported addresses: %s", esp_err_to_name(err));
        touch_cleanup();
    }
    return err;
}

// DHE04107D V1.1: separate PDM RX (I2S0) and NS4168 TX (I2S1).
// GPIO30 is active low. Keep the amplifier muted except during playback.
esp_err_t board_audio_init(void) {
    audio_lock = xSemaphoreCreateMutex();
    if (!audio_lock) return ESP_ERR_NO_MEM;
    gpio_set_level(GPIO_NUM_30, 1);
    i2s_chan_config_t input = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    input.dma_desc_num = 6;
    input.dma_frame_num = 256;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&input, NULL, &rx), TAG, "PDM RX channel");
    i2s_pdm_rx_config_t pdm = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_PDM_RX_SLOT_PCM_FMT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {.clk=GPIO_NUM_24, .din=GPIO_NUM_26, .invert_flags={.clk_inv=false}},
    };
    pdm.clk_cfg.dn_sample_mode = I2S_PDM_DSR_8S;
    pdm.slot_cfg.slot_mask = I2S_PDM_SLOT_LEFT;
    ESP_RETURN_ON_ERROR(i2s_channel_init_pdm_rx_mode(rx, &pdm), TAG, "PDM microphone");
    i2s_chan_config_t output = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    output.dma_desc_num = 6;
    output.dma_frame_num = 256;
    output.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&output, &tx, NULL), TAG, "I2S TX channel");
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk=I2S_GPIO_UNUSED, .bclk=GPIO_NUM_22, .ws=GPIO_NUM_21,
                     .dout=GPIO_NUM_23, .din=I2S_GPIO_UNUSED},
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx, &std), TAG, "NS4168 output");
    // Both channels remain disabled until a recording or playback is requested.
    audio_ready = true;
    return ESP_OK;
}

static bool mic_read(int16_t *samples, size_t frames) {
    size_t bytes = frames * sizeof(*samples), pos = 0;
    while (pos < bytes) {
        size_t got = 0;
        if (i2s_channel_read(rx, (uint8_t *)samples + pos, bytes - pos, &got, 500) != ESP_OK ||
            !got || got > bytes - pos || (got & 1u)) return false;
        pos += got;
    }
    return true;
}

uint8_t *board_record_seconds(size_t *size, unsigned seconds, unsigned *peak) {
    *size = 0;
    if (peak) *peak = 0;
    if (!audio_ready || seconds < 1 || seconds > RECORD_SECONDS) return NULL;
    if (xSemaphoreTake(audio_lock, pdMS_TO_TICKS(1500)) != pdTRUE) return NULL;
    const size_t frames = RATE * seconds;
    uint8_t *wav = heap_caps_malloc(44 + frames * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool started = false, ok = false;
    int16_t buffer[256];
    unsigned voiced = 0;
    uint64_t energy = 0;
    if (!wav) goto done;
    gpio_set_level(GPIO_NUM_30, 1);
    if (i2s_channel_enable(rx) != ESP_OK) goto done;
    started = true;
    wav_header(wav, frames, RATE);
    // Discard the initial microphone/filter settling samples.
    for (unsigned i = 0; i < 8; ++i) {
        if (!mic_read(buffer, 256)) goto done;
    }
    for (size_t p = 0; p < frames;) {
        size_t n = frames - p;
        if (n > 256) n = 256;
        if (!mic_read(buffer, n)) goto done;
        for (size_t k = 0; k < n; ++k) {
            int16_t sample = buffer[k];
            wav[44 + 2 * (p + k)] = (uint8_t)sample;
            wav[45 + 2 * (p + k)] = (uint16_t)sample >> 8;
            int absval = sample < 0 ? -(int)sample : sample;
            energy += absval;
            if (absval > 900) ++voiced;
        }
        p += n;
    }
    if (peak) *peak = voiced >= RATE / 16 ? (unsigned)(energy / frames) : 0;
    *size = 44 + frames * 2;
    ok = true;
done:
    if (started) i2s_channel_disable(rx);
    xSemaphoreGive(audio_lock);
    if (!ok) { free(wav); return NULL; }
    return wav;
}

uint8_t *board_record(size_t *size) { return board_record_seconds(size, RECORD_SECONDS, NULL); }

// Push-to-talk: bounded wait for speech, pre-roll and trailing silence. This
// does not run in the background and never sends an empty recording to STT.
uint8_t *board_record_utterance(size_t *size, bool *no_speech)
{
    enum { CHUNK=256, WAIT_CHUNKS=500, MAX_CHUNKS=750, SILENCE_CHUNKS=57, PREROLL_CHUNKS=20 };
    *size=0;*no_speech=false;
    if(!audio_ready||xSemaphoreTake(audio_lock,pdMS_TO_TICKS(1500))!=pdTRUE)return NULL;
    uint8_t *wav=heap_caps_malloc(44U+(size_t)MAX_CHUNKS*CHUNK*2U,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    bool started=false,ok=false;
    int16_t block[CHUNK];
    unsigned chunks=0,first=0,last_voice=0,streak=0,voiced=0,noise=35,peak_noise=100;
    bool detected=false;
    if(!wav)goto done;
    gpio_set_level(GPIO_NUM_30,1);
    if(i2s_channel_enable(rx)!=ESP_OK)goto done;
    started=true;
    for(unsigned i=0;i<8;i++){if(!mic_read(block,CHUNK))goto done;}
    for(;chunks<MAX_CHUNKS;chunks++){
        if(!mic_read(block,CHUNK))goto done;
        int32_t sum=0;for(unsigned i=0;i<CHUNK;i++)sum+=block[i];
        int32_t dc=sum/CHUNK;unsigned total=0,peak=0;
        for(unsigned i=0;i<CHUNK;i++){
            int32_t v=(int32_t)block[i]-dc;if(v>32767)v=32767;if(v< -32768)v=-32768;
            unsigned a=(unsigned)(v<0?-v:v);total+=a;if(a>peak)peak=a;
            size_t off=44U+((size_t)chunks*CHUNK+i)*2U;
            wav[off]=(uint8_t)v;wav[off+1]=(uint16_t)v>>8;
        }
        unsigned mean=total/CHUNK,mt=noise*2U+65U,pt=peak_noise*2U+160U;
        if(mt<90U)mt=90U;
        if(pt<520U)pt=520U;
        bool loud=mean>=mt&&(peak>=pt||mean>=mt*2U);
        if(!detected&&!loud){noise=(31U*noise+mean)/32U;peak_noise=(31U*peak_noise+peak)/32U;}
        if(loud){streak++;voiced++;last_voice=chunks;}else streak=0;
        if(!detected&&streak>=3U){detected=true;first=chunks>PREROLL_CHUNKS?chunks-PREROLL_CHUNKS:0;voiced=streak;}
        if(!detected&&chunks+1U>=WAIT_CHUNKS)break;
        if(detected&&chunks-last_voice>=SILENCE_CHUNKS){chunks++;break;}
    }
    if(!detected||voiced<8U||chunks<=first){*no_speech=true;goto done;}
    size_t frames=(size_t)(chunks-first)*CHUNK;
    memmove(wav+44,wav+44+(size_t)first*CHUNK*2U,frames*2U);
    wav_header(wav,(uint32_t)frames,RATE);*size=44U+frames*2U;ok=true;
    ESP_LOGI(TAG,"Speech captured: %u frames, %u voiced chunks",(unsigned)frames,voiced);
done:
    if(started)i2s_channel_disable(rx);
    xSemaphoreGive(audio_lock);
    if(!ok){free(wav);return NULL;}
    return wav;
}


bool board_stream_begin(void) {
    if (!audio_ready || xSemaphoreTake(audio_lock, pdMS_TO_TICKS(1500)) != pdTRUE) return false;
    gpio_set_level(GPIO_NUM_30, 1);
    if (i2s_channel_enable(tx) != ESP_OK) {
        xSemaphoreGive(audio_lock);
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(40));
    gpio_set_level(GPIO_NUM_30, 0);
    return true;
}

bool board_stream_write(const int16_t *mono, size_t frames) {
    int16_t stereo[512];
    while (frames) {
        size_t n = frames > 256 ? 256 : frames;
        // NS4168 has no programmable codec volume. Scale PCM in software.
        int gain = atomic_load(&volume);
        for (size_t i = 0; i < n; ++i) {
            int16_t v = (int16_t)((int32_t)mono[i] * gain / 100);
            stereo[2*i] = stereo[2*i+1] = v;
        }
        size_t bytes = n * 2 * sizeof(int16_t), pos = 0;
        while (pos < bytes) {
            size_t sent = 0;
            if (i2s_channel_write(tx, (const uint8_t *)stereo + pos, bytes - pos, &sent, 500) != ESP_OK ||
                !sent || sent > bytes - pos || (sent & 3u)) return false;
            pos += sent;
        }
        mono += n;
        frames -= n;
    }
    return true;
}

void board_stream_end(void) {
    // Drain queued DMA frames (6 x 256 samples at 16 kHz = 96 ms).
    vTaskDelay(pdMS_TO_TICKS(110));
    gpio_set_level(GPIO_NUM_30, 1);
    i2s_channel_disable(tx);
    xSemaphoreGive(audio_lock);
}

static bool board_play_shaped(const uint8_t *w, size_t n, unsigned pitch, unsigned warmth, bool interruptible)
{
    wav_info_t info;
    if (!audio_ready || !wav_parse(w, n, &info)) {
        ESP_LOGW(TAG,"WAV rejected: audio_ready=%d bytes=%u",audio_ready,(unsigned)n);
        return false;
    }
    ESP_LOGI(TAG,"WAV playback: rate=%u channels=%u bits=%u format=%u frames=%u volume=%d",info.rate,info.channels,info.bits,info.format,(unsigned)info.frames,atomic_load(&volume));
    if (atomic_load(&volume) == 0) return false;
    size_t out_frames = wav_output_frames(&info,RATE,pitch);
    int32_t tone_state=0;
    if (!out_frames || out_frames > RATE * 90) return false;
    if (!board_stream_begin()) return false;
    int16_t b[256];
    bool ok = true, interrupted = false;
    unsigned peak=0;
    for (size_t p = 0; p < out_frames;) {
        if (interruptible && atomic_load(&voice_stop_requested)) {
            interrupted=true;
            break;
        }
        size_t count = out_frames - p;
        if (count > 256) count = 256;
        for (size_t k = 0; k < count; ++k) {
            b[k] = wav_warm_sample(wav_interpolated(&info,p+k,RATE,pitch),warmth,&tone_state);
            unsigned amplitude=(unsigned)(b[k]<0?-(int)b[k]:b[k]);
            if(amplitude>peak)peak=amplitude;
        }
        if (!board_stream_write(b, count)) { ok = false; break; }
        p += count;
    }
    board_stream_end();
    ESP_LOGI(TAG,"WAV playback result=%d interrupted=%d peak=%u",ok,interrupted,peak);
    // An intentional interruption is successful from the TTS caller's point
    // of view. It must not be reported as a voice-offline failure.
    return interrupted || (ok&&peak>0);
}
bool board_play(const uint8_t *w,size_t n){return board_play_shaped(w,n,100,0,false);}
bool board_play_voice(const uint8_t *w,size_t n){return board_play_shaped(w,n,(unsigned)voice_pitch_get(),(unsigned)voice_warmth_get(),true);}
void board_voice_begin(void){atomic_store(&voice_stop_requested,false);atomic_store(&voice_playing,true);}
void board_voice_stop(void){atomic_store(&voice_stop_requested,true);}
void board_voice_end(void){atomic_store(&voice_playing,false);}
bool board_voice_active(void){return atomic_load(&voice_playing);}
bool board_voice_cancelled(void){return atomic_load(&voice_stop_requested);}
static i2c_master_bus_handle_t camera_bus;
static bool camera_init_attempted;
static esp_err_t camera_probe_status;
static char camera_error[160]="Camera has not been tested yet.";
const char *board_camera_last_error(void){return camera_error;}
static void camera_fail(const char *stage,int code)
{
    snprintf(camera_error,sizeof camera_error,"Camera %.90s failed (code %d).",stage,code);
    ESP_LOGE(TAG,"%s",camera_error);
}
static bool camera_init_once(void)
{
    if(video_ready)return true;
    if(camera_init_attempted){camera_fail("initialization; power cycle before retrying",0);return false;}
    // Elecrow PCB V1.1 uses SCCB on I2C1 (GPIO12/13), not the touch bus.
    if(!camera_bus){
        i2c_master_bus_config_t bus_cfg={
            .i2c_port=I2C_NUM_1,.sda_io_num=GPIO_NUM_12,.scl_io_num=GPIO_NUM_13,
            .clk_source=I2C_CLK_SRC_DEFAULT,.glitch_ignore_cnt=7,.flags.enable_internal_pullup=true,
        };
        esp_err_t err=i2c_new_master_bus(&bus_cfg,&camera_bus);
        if(err!=ESP_OK){camera_bus=NULL;camera_fail("SCCB bus initialization",err);return false;}
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_err_t probe=i2c_master_probe(camera_bus,0x30,100);
    camera_probe_status=probe;
    // A probe is useful evidence, but let the official sensor detection run
    // even when a camera needs initialization before it acknowledges SCCB.
    if(probe!=ESP_OK)ESP_LOGW(TAG,"SC2336 SCCB probe 0x30 returned %d; attempting sensor detection",probe);
    else ESP_LOGI(TAG,"SC2336 SCCB address 0x30 acknowledged");
    esp_video_init_csi_config_t csi={
        .sccb_config={.init_sccb=false,.i2c_handle=camera_bus,.freq=100000},
        .reset_pin=-1,.pwdn_pin=-1,
    };
    esp_video_init_config_t config={.csi=&csi};
    camera_init_attempted=true;
    esp_err_t err=esp_video_init(&config);
    if(err!=ESP_OK){camera_fail("sensor/CSI initialization",err);return false;}
    video_ready=true;
    return true;
}

void board_camera_configure(int brightness, int contrast, int saturation, bool hflip, bool vflip)
{
    if (brightness < 0) brightness = 0;
    if (brightness > 100) brightness = 100;
    if (contrast < 0) contrast = 0;
    if (contrast > 100) contrast = 100;
    if (saturation < 0) saturation = 0;
    if (saturation > 100) saturation = 100;
    atomic_store(&camera_brightness, brightness);
    atomic_store(&camera_contrast, contrast);
    atomic_store(&camera_saturation, saturation);
    atomic_store(&camera_hflip, hflip);
    atomic_store(&camera_vflip, vflip);
}

static unsigned camera_clamp(int n){return n<0?0U:n>255?255U:(unsigned)n;}
static uint16_t camera_adjust(uint16_t pixel,int brightness,int contrast,int saturation)
{
    int r=((pixel>>11)&31)*255/31,g=((pixel>>5)&63)*255/63,b=(pixel&31)*255/31;
    int gray=(77*r+150*g+29*b)/256;
    r=gray+(r-gray)*saturation/50;g=gray+(g-gray)*saturation/50;b=gray+(b-gray)*saturation/50;
    r=128+(r-128)*contrast/50+(brightness-50)*2;
    g=128+(g-128)*contrast/50+(brightness-50)*2;
    b=128+(b-128)*contrast/50+(brightness-50)*2;
    return (uint16_t)(((camera_clamp(r)*31U/255U)<<11)|((camera_clamp(g)*63U/255U)<<5)|(camera_clamp(b)*31U/255U));
}
// esp_video 1.1.0 DQBUF requests portMAX_DELAY even for O_NONBLOCK.
// Wrap only our capture wait, leaving the managed component unmodified.
struct esp_video;
struct esp_video_buffer_element;
extern struct esp_video_buffer_element *__real_esp_video_recv_element(struct esp_video *,uint32_t,uint32_t);
static atomic_bool camera_bounded_wait;
struct esp_video_buffer_element *__wrap_esp_video_recv_element(struct esp_video *video,uint32_t type,uint32_t ticks)
{
    if(atomic_load(&camera_bounded_wait)&&type==V4L2_BUF_TYPE_VIDEO_CAPTURE&&ticks==portMAX_DELAY)ticks=pdMS_TO_TICKS(1500);
    return __real_esp_video_recv_element(video,type,ticks);
}

typedef struct {
    int fd;
    enum v4l2_buf_type type;
    void *memory[2];
    size_t lengths[2];
    unsigned width, height;
    size_t stride, raw_bytes;
    bool streaming;
} camera_session_t;

static SemaphoreHandle_t camera_lock;
static camera_session_t camera_live={.fd=-1};
static atomic_bool camera_live_active;

static bool camera_take(TickType_t wait)
{
    if(!camera_lock)camera_lock=xSemaphoreCreateMutex();
    return camera_lock&&xSemaphoreTake(camera_lock,wait)==pdTRUE;
}
static void camera_give(void){if(camera_lock)xSemaphoreGive(camera_lock);}

static void camera_session_close(camera_session_t *session)
{
    if(!session)return;
    if(session->fd>=0){
        if(session->streaming&&ioctl(session->fd,VIDIOC_STREAMOFF,&session->type)<0){
            ESP_LOGW(TAG,"Camera STREAMOFF returned errno=%d",errno);
        }
        close(session->fd);
    }
    free(session->memory[0]);
    free(session->memory[1]);
    memset(session,0,sizeof *session);
    session->fd=-1;
}

static bool camera_session_queue(camera_session_t *session,unsigned index,const char **stage,int *code)
{
    struct v4l2_buffer buffer={
        .type=session->type,.memory=V4L2_MEMORY_USERPTR,.index=index,
        .length=session->lengths[index],
    };
    buffer.m.userptr=(unsigned long)session->memory[index];
    *stage="QBUF";
    if(ioctl(session->fd,VIDIOC_QBUF,&buffer)<0){*code=errno;return false;}
    return true;
}

static bool camera_session_dequeue(camera_session_t *session,struct v4l2_buffer *buffer,const char **stage,int *code)
{
    *buffer=(struct v4l2_buffer){.type=session->type,.memory=V4L2_MEMORY_USERPTR};
    *stage="DQBUF (CSI frame)";
    atomic_store(&camera_bounded_wait,true);
    int result=ioctl(session->fd,VIDIOC_DQBUF,buffer);
    atomic_store(&camera_bounded_wait,false);
    if(result<0){*code=errno;return false;}
    if(buffer->index>=2){*stage="frame index";*code=EINVAL;return false;}
    if((buffer->flags&V4L2_BUF_FLAG_ERROR)||buffer->bytesused<session->raw_bytes||
       buffer->bytesused>session->lengths[buffer->index]){
        *stage="frame size/CSI status";*code=EIO;return false;
    }
    return true;
}

static bool camera_session_open(camera_session_t *session,unsigned warmup,const char **stage,int *code)
{
    memset(session,0,sizeof *session);session->fd=-1;
    if(!camera_init_once()){*stage="sensor initialization";*code=EIO;return false;}
    session->fd=open("/dev/video0",O_RDONLY|O_NONBLOCK);
    if(session->fd<0){
        *stage=camera_probe_status!=ESP_OK?"SCCB 0x30 no ACK; no /dev/video0":"open /dev/video0";
        *code=errno;return false;
    }
    session->type=V4L2_BUF_TYPE_VIDEO_CAPTURE;
    struct v4l2_capability caps={0};
    *stage="QUERYCAP";if(ioctl(session->fd,VIDIOC_QUERYCAP,&caps)<0){*code=errno;return false;}
    struct v4l2_format format={.type=session->type};
    *stage="G_FMT";if(ioctl(session->fd,VIDIOC_G_FMT,&format)<0){*code=errno;return false;}
    if(format.fmt.pix.pixelformat!=V4L2_PIX_FMT_RGB565){
        format.fmt.pix.pixelformat=V4L2_PIX_FMT_RGB565;
        *stage="S_FMT RGB565";if(ioctl(session->fd,VIDIOC_S_FMT,&format)<0){*code=errno;return false;}
        *stage="G_FMT after S_FMT";if(ioctl(session->fd,VIDIOC_G_FMT,&format)<0){*code=errno;return false;}
    }
    session->width=format.fmt.pix.width;session->height=format.fmt.pix.height;
    *stage="RGB565 format validation";
    if(format.fmt.pix.pixelformat!=V4L2_PIX_FMT_RGB565||!session->width||!session->height||
       session->width>2560||session->height>1920){*code=EINVAL;return false;}
    session->stride=format.fmt.pix.bytesperline;
    if(session->stride<session->width*2U)session->stride=session->width*2U;
    if(session->stride>2560U*2U+256U){*code=EINVAL;return false;}
    session->raw_bytes=session->stride*session->height;
    ESP_LOGI(TAG,"Camera stream format %ux%u RGB565 stride=%u",session->width,session->height,(unsigned)session->stride);
    struct v4l2_requestbuffers request={.count=2,.type=session->type,.memory=V4L2_MEMORY_USERPTR};
    *stage="REQBUFS";if(ioctl(session->fd,VIDIOC_REQBUFS,&request)<0){*code=errno;return false;}
    if(request.count<2){*code=EINVAL;return false;}
    for(unsigned i=0;i<2;i++){
        struct v4l2_buffer buffer={.type=session->type,.memory=V4L2_MEMORY_USERPTR,.index=i};
        *stage="QUERYBUF";if(ioctl(session->fd,VIDIOC_QUERYBUF,&buffer)<0){*code=errno;return false;}
        session->lengths[i]=buffer.length;
        if(session->lengths[i]<session->raw_bytes||session->lengths[i]>12U*1024U*1024U){
            *stage="buffer length";*code=EINVAL;return false;
        }
        *stage="PSRAM CSI buffer allocation";
        session->memory[i]=heap_caps_aligned_alloc(64,session->lengths[i],MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!session->memory[i]){*code=ENOMEM;return false;}
        if(!camera_session_queue(session,i,stage,code))return false;
    }
    *stage="STREAMON";if(ioctl(session->fd,VIDIOC_STREAMON,&session->type)<0){*code=errno;return false;}
    session->streaming=true;
    for(unsigned frame=0;frame<warmup;frame++){
        struct v4l2_buffer buffer;
        if(!camera_session_dequeue(session,&buffer,stage,code))return false;
        if(!camera_session_queue(session,buffer.index,stage,code))return false;
    }
    return true;
}

static uint16_t camera_source_pixel(const camera_session_t *session,const uint8_t *source,unsigned x,unsigned y)
{
    const uint16_t *row=(const uint16_t *)(source+(size_t)y*session->stride);
    return row[x];
}

static void camera_frame_to_preview(const camera_session_t *session,const uint8_t *source,uint16_t *target)
{
    unsigned crop_w=session->width,crop_h=session->height,crop_x=0,crop_y=0;
    if((uint64_t)session->width*PIC_H>(uint64_t)session->height*PIC_W){
        crop_w=(unsigned)((uint64_t)session->height*PIC_W/PIC_H);crop_x=(session->width-crop_w)/2U;
    }else{
        crop_h=(unsigned)((uint64_t)session->width*PIC_H/PIC_W);crop_y=(session->height-crop_h)/2U;
    }
    int brightness=atomic_load(&camera_brightness),contrast=atomic_load(&camera_contrast),saturation=atomic_load(&camera_saturation);
    bool hflip=atomic_load(&camera_hflip),vflip=atomic_load(&camera_vflip);
    const bool adjust=brightness!=50||contrast!=50||saturation!=50;
    for(unsigned y=0;y<PIC_H;y++){
        unsigned sy=crop_y+(unsigned)((uint64_t)y*crop_h/PIC_H);
        if(vflip)sy=session->height-1U-sy;
        for(unsigned x=0;x<PIC_W;x++){
            unsigned sx=crop_x+(unsigned)((uint64_t)x*crop_w/PIC_W);
            if(hflip)sx=session->width-1U-sx;
            uint16_t pixel=camera_source_pixel(session,source,sx,sy);
            target[(size_t)y*PIC_W+x]=adjust?camera_adjust(pixel,brightness,contrast,saturation):pixel;
        }
    }
}

static uint16_t *camera_frame_to_full(const camera_session_t *session,const uint8_t *source)
{
    uint16_t *result=heap_caps_aligned_alloc(64,(size_t)session->width*session->height*2U,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!result)return NULL;
    int brightness=atomic_load(&camera_brightness),contrast=atomic_load(&camera_contrast),saturation=atomic_load(&camera_saturation);
    bool hflip=atomic_load(&camera_hflip),vflip=atomic_load(&camera_vflip);
    const bool adjust=brightness!=50||contrast!=50||saturation!=50;
    for(unsigned y=0;y<session->height;y++){
        unsigned sy=vflip?session->height-1U-y:y;
        for(unsigned x=0;x<session->width;x++){
            unsigned sx=hflip?session->width-1U-x:x;
            uint16_t pixel=camera_source_pixel(session,source,sx,sy);
            result[(size_t)y*session->width+x]=adjust?camera_adjust(pixel,brightness,contrast,saturation):pixel;
        }
    }
    return result;
}

bool board_camera_stream_start(char *out,size_t cap)
{
    if(!camera_take(pdMS_TO_TICKS(2500))){snprintf(out,cap,"Camera is busy.");return false;}
    if(atomic_load(&camera_live_active)){
        snprintf(out,cap,"Live camera already running.");camera_give();return true;
    }
    const char *stage="start";int code=0;
    bool ok=camera_session_open(&camera_live,4,&stage,&code);
    if(!ok){camera_session_close(&camera_live);camera_fail(stage,code);snprintf(out,cap,"%s",camera_error);}
    else{
        atomic_store(&camera_live_active,true);
        snprintf(camera_error,sizeof camera_error,"Live camera OK: %ux%u.",camera_live.width,camera_live.height);
        snprintf(out,cap,"Live camera started. It will stop automatically after one minute.");
    }
    camera_give();return ok;
}

bool board_camera_stream_frame(uint8_t *rgb565,size_t bytes)
{
    if(!rgb565||bytes<PIC_BYTES||!camera_take(pdMS_TO_TICKS(2000)))return false;
    if(!atomic_load(&camera_live_active)){camera_give();return false;}
    const char *stage="live frame";int code=0;struct v4l2_buffer buffer;
    bool ok=camera_session_dequeue(&camera_live,&buffer,&stage,&code);
    if(ok){
        camera_frame_to_preview(&camera_live,(const uint8_t *)camera_live.memory[buffer.index],(uint16_t *)rgb565);
        ok=camera_session_queue(&camera_live,buffer.index,&stage,&code);
    }
    if(!ok){camera_fail(stage,code);camera_session_close(&camera_live);atomic_store(&camera_live_active,false);}
    camera_give();return ok;
}

void board_camera_stream_stop(void)
{
    if(!camera_take(pdMS_TO_TICKS(2500)))return;
    camera_session_close(&camera_live);atomic_store(&camera_live_active,false);camera_give();
}
bool board_camera_stream_active(void){return atomic_load(&camera_live_active);}

static uint16_t *camera_capture_rgb565(unsigned *width,unsigned *height)
{
    *width=*height=0;
    if(!camera_take(pdMS_TO_TICKS(3000))){camera_fail("camera lock",EBUSY);return NULL;}
    if(atomic_load(&camera_live_active)){
        camera_session_close(&camera_live);atomic_store(&camera_live_active,false);
    }
    camera_session_t session={.fd=-1};const char *stage="start";int code=0;uint16_t *result=NULL;
    if(!camera_session_open(&session,5,&stage,&code))goto done;
    struct v4l2_buffer buffer;
    if(!camera_session_dequeue(&session,&buffer,&stage,&code))goto done;
    stage="RGB565 image allocation";
    result=camera_frame_to_full(&session,(const uint8_t *)session.memory[buffer.index]);
    if(!result){code=ENOMEM;goto done;}
    *width=session.width;*height=session.height;
    if(!camera_session_queue(&session,buffer.index,&stage,&code)){free(result);result=NULL;}
done:
    camera_session_close(&session);camera_give();
    if(!result)camera_fail(stage,code);
    else {snprintf(camera_error,sizeof camera_error,"Camera OK: %ux%u.",*width,*height);ESP_LOGI(TAG,"%s",camera_error);}
    return result;
}

bool board_camera_test(uint8_t *rgb565, size_t bytes, char *out, size_t cap)
{
    if (!rgb565 || bytes < PIC_BYTES) return false;
    unsigned w = 0, h = 0;
    uint16_t *source = camera_capture_rgb565(&w, &h);
    if (!source) {
        snprintf(out, cap, "%s",board_camera_last_error());
        return false;
    }
    uint16_t *target = (uint16_t *)rgb565;
    const uint16_t background = 0x0841;
    for (size_t i = 0; i < (size_t)PIC_W * PIC_H; ++i) target[i] = background;
    unsigned crop_w = w, crop_h = h, crop_x = 0, crop_y = 0;
    if ((uint64_t)w * PIC_H > (uint64_t)h * PIC_W) {
        crop_w = (unsigned)((uint64_t)h * PIC_W / PIC_H);
        crop_x = (w - crop_w) / 2U;
    } else {
        crop_h = (unsigned)((uint64_t)w * PIC_H / PIC_W);
        crop_y = (h - crop_h) / 2U;
    }
    for (unsigned y = 0; y < PIC_H; ++y) {
        unsigned sy = crop_y + (unsigned)((uint64_t)y * crop_h / PIC_H);
        for (unsigned x = 0; x < PIC_W; ++x) {
            unsigned sx = crop_x + (unsigned)((uint64_t)x * crop_w / PIC_W);
            target[(size_t)y * PIC_W + x] = source[(size_t)sy * w + sx];
        }
    }
    free(source);
    snprintf(out, cap, "Camera OK: %ux%u frame. Brightness %d, contrast %d, saturation %d.",
             w, h, atomic_load(&camera_brightness), atomic_load(&camera_contrast),
             atomic_load(&camera_saturation));
    return true;
}

uint8_t *board_snapshot(size_t *size)
{
    *size = 0;
    unsigned w = 0, h = 0;
    uint16_t *source = camera_capture_rgb565(&w, &h);
    if (!source) return NULL;
    unsigned ow = (w > 640 ? 640 : w) & ~15U;
    unsigned oh = (unsigned)((uint64_t)h * ow / w) & ~15U;
    if (ow < 16 || oh < 16) { free(source); camera_fail("JPEG image dimensions",EINVAL);return NULL; }
    size_t input_capacity = 0, output_capacity = 0;
    jpeg_encode_memory_alloc_cfg_t input_cfg = {.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER};
    jpeg_encode_memory_alloc_cfg_t output_cfg = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
    uint16_t *pixels = jpeg_alloc_encoder_mem((size_t)ow * oh * 2U, &input_cfg, &input_capacity);
    uint8_t *jpeg = jpeg_alloc_encoder_mem((size_t)ow * oh * 2U, &output_cfg, &output_capacity);
    if (!pixels || !jpeg || input_capacity<(size_t)ow*oh*2U) { free(source); free(pixels); free(jpeg); camera_fail("JPEG buffer allocation",ENOMEM);return NULL; }
    for (unsigned y = 0; y < oh; ++y) {
        unsigned sy = (unsigned)((uint64_t)y * h / oh);
        for (unsigned x = 0; x < ow; ++x) {
            unsigned sx = (unsigned)((uint64_t)x * w / ow);
            pixels[(size_t)y * ow + x] = source[(size_t)sy * w + sx];
        }
    }
    free(source);
    jpeg_encoder_handle_t encoder = NULL;
    jpeg_encode_engine_cfg_t engine = {.timeout_ms = 3000};
    jpeg_encode_cfg_t config = {
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = 78,
        .width = ow,
        .height = oh,
    };
    uint32_t actual = 0;
    uint8_t *result = NULL;
    if (jpeg_new_encoder_engine(&engine, &encoder) == ESP_OK) {
        if (jpeg_encoder_process(encoder, &config, (uint8_t *)pixels, (size_t)ow * oh * 2U,
                                 jpeg, output_capacity, &actual) == ESP_OK && actual > 0 && actual <= output_capacity) {
            result = jpeg;
            *size = actual;
            jpeg = NULL;
        }
        jpeg_del_encoder_engine(encoder);
    }
    free(pixels);
    free(jpeg);
    if(!result)camera_fail("JPEG encoding",EIO);
    return result;
}

static int16_t triangle_sample(uint32_t phase, int amplitude)
{
    uint32_t q = phase >> 30;
    uint32_t x = (phase >> 15) & 0x7fffU;
    int32_t value = (q == 0 || q == 3) ? (int32_t)x : (int32_t)(0x7fffU - x);
    value = value * 2 - 0x7fff;
    return (int16_t)(value * amplitude / 0x7fff);
}

bool board_speaker_test(char *out, size_t cap)
{
    if (!audio_ready) { snprintf(out, cap, "Speaker hardware is not initialized."); return false; }
    if (!board_stream_begin()) { snprintf(out, cap, "Speaker output could not start."); return false; }
    int16_t samples[256];
    const unsigned frequencies[] = {523, 659, 784};
    bool ok = true;
    for (unsigned tone = 0; tone < 3 && ok; ++tone) {
        uint32_t phase = 0;
        uint32_t step = (uint32_t)(((uint64_t)frequencies[tone] << 32) / RATE);
        unsigned frames = RATE / 4U;
        while (frames && ok) {
            size_t n = frames > 256 ? 256 : frames;
            for (size_t i = 0; i < n; ++i) { samples[i] = triangle_sample(phase, 5000); phase += step; }
            ok = board_stream_write(samples, n);
            frames -= (unsigned)n;
        }
        memset(samples, 0, sizeof(samples));
        unsigned silence = RATE / 20U;
        while (silence && ok) {
            size_t n = silence > 256U ? 256U : silence;
            ok = board_stream_write(samples, n);
            silence -= (unsigned)n;
        }
    }
    board_stream_end();
    snprintf(out, cap, ok ? "Speaker test completed. You should hear three clean tones." : "Speaker test failed during playback.");
    return ok;
}

bool board_microphone_test(char *out, size_t cap, bool playback)
{
    size_t bytes = 0;
    unsigned energy = 0;
    uint8_t *wav = board_record_seconds(&bytes, 2, &energy);
    if (!wav) { snprintf(out, cap, "Microphone test failed. Check PDM audio hardware."); return false; }
    bool speech = energy >= 120;
    bool played = !playback || board_play(wav, bytes);
    free(wav);
    snprintf(out, cap, "Microphone %s: level %u.%s", speech ? "OK" : "very quiet", energy,
             playback ? (played ? " Recording played back." : " Playback failed.") : "");
    return speech && played;
}
