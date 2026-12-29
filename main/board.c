#include "app.h"
#include "wav.h"
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "esp_check.h"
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
#include "driver/jpeg_encode.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "es7210_adc.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define W 1024
#define H 600
static const char*TAG="P4-board";
static i2c_master_bus_handle_t bus;
static esp_ldo_channel_handle_t ldo;
static esp_codec_dev_handle_t speaker,microphone;
static i2s_chan_handle_t tx,rx;
static bool backlight_ready=false, audio_ready=false, video_ready=false;
static int volume=55;
void board_brightness(int p){if(!backlight_ready)return;if(p<10)p=10;if(p>100)p=100;ledc_set_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,(1023*p)/100);ledc_update_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0);}
void board_volume(int p){volume=p<0?0:p>100?100:p;if(audio_ready)esp_codec_dev_set_out_vol(speaker,volume);}
bool board_audio_ready(void){return audio_ready;}
esp_err_t board_display_init(void){
 gpio_set_direction(GPIO_NUM_31,GPIO_MODE_OUTPUT);gpio_set_level(GPIO_NUM_31,0);
 gpio_set_direction(GPIO_NUM_30,GPIO_MODE_OUTPUT);gpio_set_level(GPIO_NUM_30,1);
 i2c_master_bus_config_t i2c={.i2c_port=I2C_NUM_0,.sda_io_num=GPIO_NUM_45,.scl_io_num=GPIO_NUM_46,.clk_source=I2C_CLK_SRC_DEFAULT,.glitch_ignore_cnt=7,.flags.enable_internal_pullup=true};
 ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c,&bus),TAG,"I2C");
 esp_ldo_channel_config_t pwr={.chan_id=3,.voltage_mv=2500};ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&pwr,&ldo),TAG,"MIPI LDO");vTaskDelay(pdMS_TO_TICKS(100));
 esp_lcd_dsi_bus_handle_t dsi;esp_lcd_dsi_bus_config_t dsi_cfg=EK79007_PANEL_BUS_DSI_2CH_CONFIG();ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&dsi_cfg,&dsi),TAG,"DSI");
 esp_lcd_panel_io_handle_t dbi;esp_lcd_dbi_io_config_t dbi_cfg={.virtual_channel=0,.lcd_cmd_bits=8,.lcd_param_bits=8};ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(dsi,&dbi_cfg,&dbi),TAG,"DBI");
 esp_lcd_dpi_panel_config_t dpi=EK79007_1024_600_PANEL_60HZ_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);dpi.num_fbs=1;
 ek79007_vendor_config_t vendor = {
     .mipi_config = {
         .dsi_bus = dsi,
         .dpi_config = &dpi,
     },
 };
 esp_lcd_panel_dev_config_t panel_cfg={.reset_gpio_num=-1,.rgb_ele_order=LCD_RGB_ELEMENT_ORDER_RGB,.bits_per_pixel=16,.vendor_config=&vendor};esp_lcd_panel_handle_t panel;ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(dbi,&panel_cfg,&panel),TAG,"EK79007");ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel),TAG,"LCD reset");ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel),TAG,"LCD init");ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel,true),TAG,"LCD on");
 lvgl_port_cfg_t lv_cfg=ESP_LVGL_PORT_INIT_CONFIG();lv_cfg.task_stack=16384;ESP_RETURN_ON_ERROR(lvgl_port_init(&lv_cfg),TAG,"LVGL");
 lvgl_port_display_cfg_t dc={.io_handle=dbi,.panel_handle=panel,.buffer_size=W*60,.double_buffer=true,.hres=W,.vres=H,.color_format=LV_COLOR_FORMAT_RGB565,.flags={.buff_spiram=true}};
 lvgl_port_display_dsi_cfg_t dcfg={0};lv_display_t *disp=lvgl_port_add_disp_dsi(&dc,&dcfg);if(!disp)return ESP_FAIL;
 esp_lcd_panel_io_handle_t tio;esp_lcd_panel_io_i2c_config_t tc=ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();tc.scl_speed_hz=100000;
 ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus,&tc,&tio),TAG,"touch bus");static esp_lcd_touch_io_gt911_config_t gt;gt.dev_addr=tc.dev_addr;
 esp_lcd_touch_config_t tcfg={.x_max=W,.y_max=H,.rst_gpio_num=GPIO_NUM_40,.int_gpio_num=GPIO_NUM_42,.levels={.reset=0,.interrupt=0},.driver_data=&gt};esp_lcd_touch_handle_t touch;ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(tio,&tcfg,&touch),TAG,"GT911");
 lvgl_port_touch_cfg_t ltc={.disp=disp,.handle=touch};if(!lvgl_port_add_touch(&ltc))return ESP_FAIL;
 ledc_timer_config_t timer={.speed_mode=LEDC_LOW_SPEED_MODE,.duty_resolution=LEDC_TIMER_10_BIT,.timer_num=LEDC_TIMER_0,.freq_hz=10000,.clk_cfg=LEDC_AUTO_CLK};ESP_RETURN_ON_ERROR(ledc_timer_config(&timer),TAG,"PWM timer");ledc_channel_config_t ch={.gpio_num=31,.speed_mode=LEDC_LOW_SPEED_MODE,.channel=LEDC_CHANNEL_0,.timer_sel=LEDC_TIMER_0,.duty=0};ESP_RETURN_ON_ERROR(ledc_channel_config(&ch),TAG,"PWM");backlight_ready=true;return ESP_OK;
}
esp_err_t board_audio_init(void){
 i2s_chan_config_t cc=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,I2S_ROLE_MASTER);ESP_RETURN_ON_ERROR(i2s_new_channel(&cc,&tx,&rx),TAG,"I2S channels");
 i2s_std_config_t c={.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(RATE),.slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO),.gpio_cfg={.mclk=GPIO_NUM_24,.bclk=GPIO_NUM_22,.ws=GPIO_NUM_21,.dout=GPIO_NUM_23,.din=GPIO_NUM_25}};
 ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx,&c),TAG,"TX");ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(rx,&c),TAG,"RX");ESP_RETURN_ON_ERROR(i2s_channel_enable(tx),TAG,"TX enable");ESP_RETURN_ON_ERROR(i2s_channel_enable(rx),TAG,"RX enable");
 audio_codec_i2s_cfg_t i2sc={.port=I2S_NUM_0,.rx_handle=rx,.tx_handle=tx};const audio_codec_data_if_t *data=audio_codec_new_i2s_data(&i2sc);if(!data)return ESP_FAIL;
 audio_codec_i2c_cfg_t ic={.port=I2C_NUM_0,.addr=ES8311_CODEC_DEFAULT_ADDR,.bus_handle=bus};const audio_codec_ctrl_if_t *out=audio_codec_new_i2c_ctrl(&ic);ic.addr=ES7210_CODEC_DEFAULT_ADDR;const audio_codec_ctrl_if_t *in=audio_codec_new_i2c_ctrl(&ic);const audio_codec_gpio_if_t *gpio=audio_codec_new_gpio();if(!out||!in||!gpio)return ESP_FAIL;
 es8311_codec_cfg_t dac={.ctrl_if=out,.gpio_if=gpio,.codec_mode=ESP_CODEC_DEV_WORK_MODE_DAC,.master_mode=false,.use_mclk=true,.pa_pin=GPIO_NUM_30,.pa_reverted=true,.mclk_div=256,.hw_gain={.pa_voltage=5.0,.codec_dac_voltage=3.3}};
 es7210_codec_cfg_t adc={.ctrl_if=in,.master_mode=false,.mic_selected=ES7210_SEL_MIC1|ES7210_SEL_MIC2,.mclk_div=256};
 const audio_codec_if_t *dac_if=es8311_codec_new(&dac),*adc_if=es7210_codec_new(&adc);if(!dac_if||!adc_if)return ESP_FAIL;
 esp_codec_dev_cfg_t d={.dev_type=ESP_CODEC_DEV_TYPE_OUT,.codec_if=dac_if,.data_if=data};speaker=esp_codec_dev_new(&d);d.dev_type=ESP_CODEC_DEV_TYPE_IN;d.codec_if=adc_if;microphone=esp_codec_dev_new(&d);if(!speaker||!microphone)return ESP_FAIL;
 esp_codec_dev_sample_info_t sample={.bits_per_sample=16,.channel=2,.channel_mask=3,.sample_rate=RATE};if(esp_codec_dev_open(speaker,&sample)!=0||esp_codec_dev_open(microphone,&sample)!=0){gpio_set_level(GPIO_NUM_30,1);return ESP_FAIL;}esp_codec_dev_set_in_gain(microphone,24);esp_codec_dev_set_out_mute(speaker,true);gpio_set_level(GPIO_NUM_30,1);audio_ready=true;return ESP_OK;
}
uint8_t *board_record_seconds(size_t *size,unsigned seconds,unsigned *peak){
 *size=0;if(peak)*peak=0;if(!audio_ready||seconds<1||seconds>RECORD_SECONDS)return NULL;
 const size_t frames=RATE*seconds;uint8_t *wav=heap_caps_malloc(44+frames*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!wav)return NULL;
 wav_header(wav,frames,RATE);int16_t buffer[512];esp_codec_dev_set_out_mute(speaker,true);gpio_set_level(GPIO_NUM_30,1);
 for(int i=0;i<8;i++){if(esp_codec_dev_read(microphone,buffer,sizeof buffer)!=0){free(wav);return NULL;}}
 unsigned voiced=0;uint64_t energy=0;for(size_t p=0;p<frames;){size_t n=frames-p;if(n>256)n=256;if(esp_codec_dev_read(microphone,buffer,n*4)!=0){free(wav);return NULL;}
 for(size_t k=0;k<n;k++){int16_t sample=(int16_t)(((int32_t)buffer[2*k]+buffer[2*k+1])/2);wav[44+2*(p+k)]=sample;wav[45+2*(p+k)]=(uint16_t)sample>>8;int absval=sample<0?-(int)sample:sample;energy+=absval;if(absval>900)voiced++;}p+=n;}
 // Coarse energy gate, not a trained wake-word engine. Require ~60ms of speech-like energy.
 if (peak) {
     *peak = voiced >= RATE / 16 ? (unsigned)(energy / frames) : 0;
 }
 *size = 44 + frames * 2;
 return wav;
}
uint8_t *board_record(size_t *size){return board_record_seconds(size,RECORD_SECONDS,NULL);}
bool board_stream_begin(void){if(!audio_ready)return false;esp_codec_dev_set_out_vol(speaker,volume);gpio_set_level(GPIO_NUM_30,0);vTaskDelay(pdMS_TO_TICKS(40));esp_codec_dev_set_out_mute(speaker,false);return true;}
bool board_stream_write(const int16_t *mono,size_t frames){int16_t stereo[512];while(frames){size_t n=frames>256?256:frames;for(size_t i=0;i<n;i++)stereo[2*i]=stereo[2*i+1]=mono[i];if(esp_codec_dev_write(speaker,stereo,n*4)!=0)return false;mono+=n;frames-=n;}return true;}
void board_stream_end(void){if(audio_ready){esp_codec_dev_set_out_mute(speaker,true);gpio_set_level(GPIO_NUM_30,1);}}
bool board_play(const uint8_t*w,size_t n){wav_info_t info;if(!audio_ready||!wav_parse(w,n,&info))return false;if(!volume)return true;size_t out_frames=(uint64_t)info.frames*RATE/info.rate;if(out_frames>RATE*90)return false;int16_t b[512];esp_codec_dev_set_out_vol(speaker,volume);gpio_set_level(GPIO_NUM_30,0);vTaskDelay(pdMS_TO_TICKS(80));esp_codec_dev_set_out_mute(speaker,false);bool ok=true;
 for(size_t p=0;p<out_frames;){size_t count=out_frames-p;if(count>256)count=256;for(size_t k=0;k<count;k++){size_t src=(uint64_t)(p+k)*info.rate/RATE;int16_t v=wav_sample(&info,src);b[k*2]=v;b[k*2+1]=v;}if(esp_codec_dev_write(speaker,b,count*4)!=0){ok=false;break;}p+=count;}vTaskDelay(pdMS_TO_TICKS(80));esp_codec_dev_set_out_mute(speaker,true);gpio_set_level(GPIO_NUM_30,1);return ok;
}
uint8_t *board_snapshot(size_t *size){*size=0;if(!video_ready){esp_video_init_csi_config_t csi={.sccb_config={.init_sccb=true,.i2c_config={.port=1,.scl_pin=GPIO_NUM_13,.sda_pin=GPIO_NUM_12},.freq=100000},.reset_pin=-1,.pwdn_pin=-1};esp_video_init_config_t c={.csi=&csi};if(esp_video_init(&c)!=ESP_OK)return NULL;video_ready=true;}
 int fd=open("/dev/video0",O_RDONLY|O_NONBLOCK);if(fd<0)return NULL;uint8_t *result=NULL;void *mem[2]={NULL,NULL};size_t lens[2]={0,0};bool streaming=false;enum v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE;struct v4l2_format f={.type=type};if(ioctl(fd,VIDIOC_G_FMT,&f)<0)goto done;f.fmt.pix.pixelformat=V4L2_PIX_FMT_RGB565;if(ioctl(fd,VIDIOC_S_FMT,&f)<0||f.fmt.pix.pixelformat!=V4L2_PIX_FMT_RGB565)goto done;unsigned w=f.fmt.pix.width,h=f.fmt.pix.height;if(!w||!h||w>2560||h>1920)goto done;size_t stride=f.fmt.pix.bytesperline;if(stride<w*2)stride=w*2;size_t raw=stride*h;struct v4l2_requestbuffers req={.count=2,.type=type,.memory=V4L2_MEMORY_USERPTR};if(ioctl(fd,VIDIOC_REQBUFS,&req)<0||req.count<2)goto done;
 for(unsigned i=0;i<2;i++){struct v4l2_buffer b={.type=type,.memory=V4L2_MEMORY_USERPTR,.index=i};if(ioctl(fd,VIDIOC_QUERYBUF,&b)<0)goto done;lens[i]=b.length>raw?b.length:raw;mem[i]=heap_caps_aligned_alloc(64,lens[i],MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!mem[i])goto done;b.m.userptr=(unsigned long)mem[i];b.length=lens[i];if(ioctl(fd,VIDIOC_QBUF,&b)<0)goto done;}
 if (ioctl(fd, VIDIOC_STREAMON, &type) < 0) {
     goto done;
 }
 streaming = true;
 for(int frame=0;frame<6;frame++){struct v4l2_buffer b={.type=type,.memory=V4L2_MEMORY_USERPTR};int ret=-1;for(int tries=0;tries<100;tries++){ret=ioctl(fd,VIDIOC_DQBUF,&b);if(ret==0)break;if(errno!=EAGAIN)break;vTaskDelay(pdMS_TO_TICKS(20));}if(ret<0||b.index>=2)goto done;if(frame<5){if(ioctl(fd,VIDIOC_QBUF,&b)<0)goto done;continue;}if(b.bytesused<raw||lens[b.index]<raw)goto done;
  // Downscale into a packed, aligned RGB565 buffer (preserve aspect ratio).
  unsigned ow=(w>640?640:w)&~15u,oh=(unsigned)((uint64_t)h*ow/w)&~15u;if(ow<16||oh<16)goto done;size_t in_cap=0,out_cap=0;jpeg_encode_memory_alloc_cfg_t im={.buffer_direction=JPEG_ENC_ALLOC_INPUT_BUFFER},om={.buffer_direction=JPEG_ENC_ALLOC_OUTPUT_BUFFER};uint16_t *pixels=jpeg_alloc_encoder_mem(ow*oh*2,&im,&in_cap);uint8_t *jpeg=jpeg_alloc_encoder_mem(ow*oh*2,&om,&out_cap);if(!pixels||!jpeg){free(pixels);free(jpeg);goto done;}
  for(unsigned y=0;y<oh;y++){const uint16_t *row=(const uint16_t*)((uint8_t*)mem[b.index]+(uint64_t)y*h/oh*stride);for(unsigned x=0;x<ow;x++)pixels[y*ow+x]=row[(uint64_t)x*w/ow];}
  jpeg_encoder_handle_t encoder=NULL;jpeg_encode_engine_cfg_t ec={.timeout_ms=3000};jpeg_encode_cfg_t cfg={.src_type=JPEG_ENCODE_IN_FORMAT_RGB565,.sub_sample=JPEG_DOWN_SAMPLING_YUV422,.image_quality=78,.width=ow,.height=oh};uint32_t actual=0;
  if(jpeg_new_encoder_engine(&ec,&encoder)==ESP_OK){if(jpeg_encoder_process(encoder,&cfg,(uint8_t*)pixels,ow*oh*2,jpeg,out_cap,&actual)==ESP_OK&&actual>0&&actual<=out_cap){result=jpeg;*size=actual;jpeg=NULL;}jpeg_del_encoder_engine(encoder);}free(pixels);free(jpeg);break;
 }
 done: if(streaming)ioctl(fd,VIDIOC_STREAMOFF,&type);close(fd);free(mem[0]);free(mem[1]);return result;
}
