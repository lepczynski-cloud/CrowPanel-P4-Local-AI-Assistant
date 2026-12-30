#include "app.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/jpeg_decode.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

#define SD_ROOT "/sdcard"
#define SD_MUSIC_DIR SD_ROOT "/music"
#define SD_PICTURES_DIR SD_ROOT "/pictures"
#define SD_PHOTOS_DIR SD_ROOT "/photos"
#define SD_PLAYLISTS_DIR SD_ROOT "/playlists"
#define STORAGE_MAX_JPEG_BYTES (8U * 1024U * 1024U)
#define STORAGE_MAX_JPEG_PIXELS (1920U * 1088U)

static const char *TAG = "storage";
static SemaphoreHandle_t storage_lock;
static sdmmc_card_t *storage_card;
static storage_status_t cached;

typedef struct {
    char path[256];
    char title[96];
} picture_entry_t;

static bool copy_text_checked(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0 || !src) return false;
    size_t n = 0;
    while (n < cap && src[n]) n++;
    if (n >= cap) { dst[0] = 0; return false; }
    memcpy(dst, src, n + 1);
    return true;
}

static void storage_take(void)
{
    if (!storage_lock) storage_lock = xSemaphoreCreateMutex();
    if (storage_lock) xSemaphoreTake(storage_lock, portMAX_DELAY);
}

static void storage_give(void)
{
    if (storage_lock) xSemaphoreGive(storage_lock);
}

static bool extension_is(const char *name, const char *a, const char *b)
{
    const char *ext = strrchr(name ? name : "", '.');
    return ext && (!strcasecmp(ext, a) || (b && !strcasecmp(ext, b)));
}

static bool is_music_file(const char *name)
{
    return extension_is(name, ".mp3", ".wav");
}

static bool is_picture_file(const char *name)
{
    return extension_is(name, ".jpg", ".jpeg");
}

static bool text_contains(const char *text, const char *query)
{
    if (!query || !*query) return true;
    if (!text) return false;
    const size_t n = strlen(query);
    for (const char *p = text; *p; ++p) {
        if (!strncasecmp(p, query, n)) return true;
    }
    return false;
}

static void ensure_directory(const char *path)
{
    if (mkdir(path, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "Could not create %s: errno=%d", path, errno);
    }
}

static unsigned count_files(const char *dir, bool pictures, unsigned depth)
{
    if (depth > 7) return 0;
    DIR *handle = opendir(dir);
    if (!handle) return 0;
    unsigned count = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char path[320];
        if (snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) count += count_files(path, pictures, depth + 1);
        else if (S_ISREG(st.st_mode) && (pictures ? is_picture_file(entry->d_name) : is_music_file(entry->d_name))) count++;
    }
    closedir(handle);
    return count;
}

static void refresh_locked(void)
{
    cached.total_bytes = 0;
    cached.free_bytes = 0;
    cached.music_count = 0;
    cached.picture_count = 0;
    if (!cached.mounted) {
        snprintf(cached.detail, sizeof(cached.detail), "No microSD card mounted");
        return;
    }
    // Query the mounted FatFs volume using the ESP-IDF 5.5 API.
    uint64_t total = 0, available = 0;
    const esp_err_t capacity_err = esp_vfs_fat_info(SD_ROOT, &total, &available);
    if (capacity_err == ESP_OK && total > 0 && available <= total) {
        cached.total_bytes = total;
        cached.free_bytes = available;
    } else if (capacity_err != ESP_OK) {
        ESP_LOGW(TAG, "microSD capacity unavailable: %s", esp_err_to_name(capacity_err));
    } else {
        ESP_LOGW(TAG, "microSD reported inconsistent capacity values");
    }
    cached.music_count = count_files(SD_MUSIC_DIR, false, 0);
    cached.picture_count = count_files(SD_PICTURES_DIR, true, 0) + count_files(SD_PHOTOS_DIR, true, 0);
    snprintf(cached.detail, sizeof(cached.detail), "%s", cached.total_bytes ?
             "FAT microSD ready" : "FAT microSD ready; capacity unavailable");
}

bool storage_mount(void)
{
    storage_take();
    if (!storage_lock) return false;
    if (cached.mounted) {
        refresh_locked();
        storage_give();
        return true;
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = 10000;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = GPIO_NUM_43;
    slot.cmd = GPIO_NUM_44;
    slot.d0 = GPIO_NUM_39;
    slot.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 16,
        .allocation_unit_size = 16 * 1024,
        .disk_status_check_enable = true,
    };
    const esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_ROOT, &host, &slot, &mount_cfg, &storage_card);
    if (err != ESP_OK) {
        cached.mounted = false;
        snprintf(cached.detail, sizeof(cached.detail), "microSD unavailable: %s", esp_err_to_name(err));
        ESP_LOGI(TAG, "%s", cached.detail);
        storage_give();
        return false;
    }

    cached.mounted = true;
    ensure_directory(SD_MUSIC_DIR);
    ensure_directory(SD_PICTURES_DIR);
    ensure_directory(SD_PHOTOS_DIR);
    ensure_directory(SD_PLAYLISTS_DIR);
    refresh_locked();
    ESP_LOGI(TAG, "microSD mounted: total=%llu free=%llu music=%u pictures=%u",
             (unsigned long long)cached.total_bytes, (unsigned long long)cached.free_bytes,
             cached.music_count, cached.picture_count);
    storage_give();
    return true;
}

bool storage_refresh(void)
{
    if (!storage_mount()) return false;
    storage_take();
    refresh_locked();
    storage_give();
    return true;
}

void storage_status(storage_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    storage_take();
    if (storage_lock) *out = cached;
    storage_give();
}

static void human_bytes(uint64_t bytes, char *out, size_t cap)
{
    const uint64_t gib = 1024ULL * 1024ULL * 1024ULL;
    const uint64_t mib = 1024ULL * 1024ULL;
    if (bytes >= gib) {
        uint64_t whole = bytes / gib;
        unsigned tenths = (unsigned)(((bytes % gib) * 10U + gib / 2U) / gib);
        if (tenths == 10U) { ++whole; tenths = 0; }
        snprintf(out, cap, "%llu.%c GB", (unsigned long long)whole, (int)('0' + tenths));
    } else {
        snprintf(out, cap, "%llu MB", (unsigned long long)((bytes + mib / 2U) / mib));
    }
}

bool storage_status_cards(char *out, size_t cap)
{
    if (!storage_refresh()) {
        storage_status_t status;
        storage_status(&status);
        snprintf(out, cap, "%s. Format the card as FAT32, not NTFS.", status.detail);
        return false;
    }
    storage_status_t status;
    storage_status(&status);
    char total[32], free_space[32], music[32], pictures[32];
    if (status.total_bytes) {
        human_bytes(status.total_bytes, total, sizeof(total));
        human_bytes(status.free_bytes, free_space, sizeof(free_space));
    } else {
        snprintf(total, sizeof(total), "Unknown");
        snprintf(free_space, sizeof(free_space), "Unknown");
    }
    snprintf(music, sizeof(music), "%u MP3/WAV", status.music_count);
    snprintf(pictures, sizeof(pictures), "%u JPEG", status.picture_count);
    card_t cards[4] = {
        {.label = "CARD", .percent = -1},
        {.label = "FREE SPACE", .percent = status.total_bytes ? (int)(status.free_bytes * 100U / status.total_bytes) : -1},
        {.label = "MUSIC", .percent = -1},
        {.label = "PICTURES", .percent = -1},
    };
    snprintf(cards[0].value, sizeof(cards[0].value), "%s", total);
    snprintf(cards[1].value, sizeof(cards[1].value), "%s", free_space);
    snprintf(cards[2].value, sizeof(cards[2].value), "%s", music);
    snprintf(cards[3].value, sizeof(cards[3].value), "%s", pictures);
    visual_cards("microSD storage", cards, 4);
    if (status.total_bytes) {
        snprintf(out, cap, "microSD ready. %s free of %s. %u music files and %u pictures.",
                 free_space, total, status.music_count, status.picture_count);
    } else {
        snprintf(out, cap, "microSD ready. Capacity unavailable. %u music files and %u pictures.",
                 status.music_count, status.picture_count);
    }
    return true;
}

static unsigned collect_pictures(const char *dir, const char *query, picture_entry_t *items,
                                 unsigned count, unsigned max_count, unsigned depth)
{
    if (depth > 7 || count >= max_count) return count;
    DIR *handle = opendir(dir);
    if (!handle) return count;
    struct dirent *entry;
    while (count < max_count && (entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char path[320];
        if (snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            count = collect_pictures(path, query, items, count, max_count, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !is_picture_file(entry->d_name)) continue;
        const char *relative = path;
        if (!strncmp(relative, SD_ROOT "/", strlen(SD_ROOT) + 1)) relative += strlen(SD_ROOT) + 1;
        if (!text_contains(entry->d_name, query) && !text_contains(relative, query)) continue;
        if (!copy_text_checked(items[count].path, sizeof(items[count].path), path) ||
            !copy_text_checked(items[count].title, sizeof(items[count].title), relative)) continue;
        count++;
    }
    closedir(handle);
    return count;
}

bool storage_list_pictures(const char *query, char *out, size_t cap)
{
    if (!storage_mount()) {
        snprintf(out, cap, "No readable microSD card. Use FAT32 and place JPEG files in /pictures.");
        return false;
    }
    picture_entry_t items[6] = {0};
    unsigned count = collect_pictures(SD_PICTURES_DIR, query, items, 0, 6, 0);
    if (count < 6) count = collect_pictures(SD_PHOTOS_DIR, query, items, count, 6, 0);
    if (!count) {
        snprintf(out, cap, query && *query ? "No matching JPEG image on microSD." : "No JPEG images in /pictures or /photos.");
        return false;
    }
    card_t cards[6] = {0};
    for (unsigned i = 0; i < count; ++i) {
        snprintf(cards[i].label, sizeof(cards[i].label), "IMAGE %u", i + 1);
        copy_text_checked(cards[i].value, sizeof(cards[i].value), items[i].title);
        cards[i].percent = -1;
    }
    visual_cards("Pictures on microSD", cards, count);
    snprintf(out, cap, "I found %u picture%s. Say show picture followed by a file name.",
             count, count == 1 ? "" : "s");
    return true;
}

static uint8_t *read_file(const char *path, size_t limit, size_t *size)
{
    *size = 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > limit) return NULL;
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    uint8_t *data = heap_caps_aligned_alloc(64, (size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!data) {
        fclose(file);
        return NULL;
    }
    const size_t got = fread(data, 1, (size_t)st.st_size, file);
    fclose(file);
    if (got != (size_t)st.st_size) {
        free(data);
        return NULL;
    }
    *size = got;
    return data;
}

static bool decode_picture(const char *path, const char *title, char *out, size_t cap)
{
    if (out && cap) out[0] = 0;
    size_t jpeg_size = 0;
    uint8_t *jpeg = read_file(path, STORAGE_MAX_JPEG_BYTES, &jpeg_size);
    if (!jpeg) {
        snprintf(out, cap, "The selected JPEG cannot be read or is larger than 8 MB.");
        return false;
    }
    jpeg_decode_picture_info_t info = {0};
    if (jpeg_decoder_get_info(jpeg, (uint32_t)jpeg_size, &info) != ESP_OK || !info.width || !info.height) {
        free(jpeg);
        snprintf(out, cap, "The selected file is not a supported JPEG image.");
        return false;
    }
    const unsigned padded_w = (info.width + 15U) & ~15U;
    const unsigned padded_h = (info.height + 15U) & ~15U;
    if ((uint64_t)padded_w * padded_h > STORAGE_MAX_JPEG_PIXELS) {
        free(jpeg);
        snprintf(out, cap, "This JPEG is too large. Use an image up to about 1920 x 1080 pixels.");
        return false;
    }

    const size_t requested = (size_t)padded_w * padded_h * 2U;
    size_t allocated = 0;
    const jpeg_decode_memory_alloc_cfg_t memory_cfg = {.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER};
    uint8_t *decoded = jpeg_alloc_decoder_mem(requested, &memory_cfg, &allocated);
    uint16_t *picture = heap_caps_malloc(PIC_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    jpeg_decoder_handle_t decoder = NULL;
    bool ok = false;
    if (!decoded || allocated < requested || !picture) goto done;

    const jpeg_decode_engine_cfg_t engine_cfg = {.intr_priority = 0, .timeout_ms = 3000};
    if (jpeg_new_decoder_engine(&engine_cfg, &decoder) != ESP_OK) goto done;
    const jpeg_decode_cfg_t decode_cfg = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
        .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
    };
    uint32_t decoded_size = 0;
    if (jpeg_decoder_process(decoder, &decode_cfg, jpeg, (uint32_t)jpeg_size,
                             decoded, (uint32_t)allocated, &decoded_size) != ESP_OK ||
        decoded_size < requested) goto done;

    const uint16_t *source = (const uint16_t *)decoded;
    unsigned crop_w = info.width, crop_h = info.height, crop_x = 0, crop_y = 0;
    if ((uint64_t)info.width * PIC_H > (uint64_t)info.height * PIC_W) {
        crop_w = (unsigned)((uint64_t)info.height * PIC_W / PIC_H);
        crop_x = (info.width - crop_w) / 2U;
    } else {
        crop_h = (unsigned)((uint64_t)info.width * PIC_H / PIC_W);
        crop_y = (info.height - crop_h) / 2U;
    }
    for (unsigned y = 0; y < PIC_H; ++y) {
        const unsigned sy = crop_y + (unsigned)((uint64_t)y * crop_h / PIC_H);
        for (unsigned x = 0; x < PIC_W; ++x) {
            const unsigned sx = crop_x + (unsigned)((uint64_t)x * crop_w / PIC_W);
            picture[(size_t)y * PIC_W + x] = source[(size_t)sy * padded_w + sx];
        }
    }
    visual_picture(title, (const uint8_t *)picture);
    snprintf(out, cap, "Showing %s from microSD.", title);
    ok = true;

done:
    if (decoder) jpeg_del_decoder_engine(decoder);
    free(decoded);
    free(picture);
    free(jpeg);
    if (!ok && !out[0]) snprintf(out, cap, "JPEG decoding failed.");
    return ok;
}

bool storage_show_picture(const char *query, char *out, size_t cap)
{
    if (!query || !*query) return storage_list_pictures(NULL, out, cap);
    if (!storage_mount()) {
        snprintf(out, cap, "No readable microSD card.");
        return false;
    }
    picture_entry_t items[2] = {0};
    unsigned count = collect_pictures(SD_PICTURES_DIR, query, items, 0, 2, 0);
    if (count < 2) count = collect_pictures(SD_PHOTOS_DIR, query, items, count, 2, 0);
    if (!count) {
        snprintf(out, cap, "No matching JPEG image on microSD.");
        return false;
    }
    if (count > 1) return storage_list_pictures(query, out, cap);
    return decode_picture(items[0].path, items[0].title, out, cap);
}

bool storage_save_camera_photo(char *out, size_t cap)
{
    if (!storage_mount()) {
        snprintf(out, cap, "No writable FAT32 microSD card.");
        return false;
    }
    size_t jpeg_size = 0;
    uint8_t *jpeg = board_snapshot(&jpeg_size);
    if (!jpeg || !jpeg_size) {
        free(jpeg);
        snprintf(out, cap, "Camera capture failed. Check the CSI cable and camera test.");
        return false;
    }
    char filename[96];
    const time_t now = time(NULL);
    if (now >= 1700000000) {
        struct tm local;
        if (localtime_r(&now, &local)) {
            strftime(filename, sizeof(filename), "Hector_%Y%m%d_%H%M%S.jpg", &local);
        } else {
            snprintf(filename, sizeof(filename), "Hector_%llu.jpg", (unsigned long long)(esp_timer_get_time() / 1000));
        }
    } else {
        snprintf(filename, sizeof(filename), "Hector_%llu.jpg", (unsigned long long)(esp_timer_get_time() / 1000));
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", SD_PHOTOS_DIR, filename);
    FILE *file = fopen(path, "wb");
    bool ok = file && fwrite(jpeg, 1, jpeg_size, file) == jpeg_size && fflush(file) == 0;
    if (file) fclose(file);
    free(jpeg);
    if (!ok) {
        remove(path);
        snprintf(out, cap, "The photo could not be written to microSD.");
        return false;
    }
    storage_refresh();
    snprintf(out, cap, "Photo saved as photos/%s.", filename);
    return true;
}
