#include "app.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <stdatomic.h>
#include "esp_lvgl_port.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *UI_TAG="hector-ui";
static bool create_settings_ui(void);
static void create_display_test(void);
static void ui_heap_checkpoint(const char *stage)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    ESP_LOGI(UI_TAG, "%s: LVGL free=%u largest=%u used=%u%%", stage,
             (unsigned)m.free_size, (unsigned)m.free_biggest_size, (unsigned)m.used_pct);
}
static bool ui_memory_available(const char *stage)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    /*
     * The allocator is intentionally composed of 64 KiB TLSF pools. After
     * allocator metadata, the largest usable block is slightly below 64 KiB,
     * so testing for a full 64 KiB block would reject a healthy allocator.
     */
    if (m.free_size >= 384U * 1024U && m.free_biggest_size >= 48U * 1024U) return true;
    ESP_LOGE(UI_TAG, "%s: insufficient LVGL memory: free=%u largest=%u", stage,
             (unsigned)m.free_size, (unsigned)m.free_biggest_size);
    return false;
}

// A persistent music dock sits below the assistant and context cards.
static lv_obj_t *screen,*home,*setup,*keyboard,*fields,*status,*result,*ring,*core,*context,*chatbox,*visualbox,*musicbox,*musiclist,*context_title,*clock_label,*timer_label,*wake_label,*music_title,*music_status,*music_toggle_label,*list_info,*yesbtn,*nobtn,*talkbtn,*visionbtn,*music_toggle,*connect_button,*volume_slider,*brightness_slider,*speak_switch,*lang_switch,*wake_switch,*form_info,*ap_status_label,*canvas,*bigclock,*bars[10];
static lv_obj_t *boot_status,*boot_track,*boot_scan;
static lv_timer_t *boot_motion_timer;
static atomic_bool home_rendered;
static void home_render_event(lv_event_t *event)
{
    (void)event;
    if (!atomic_load(&home_rendered) && lv_screen_active() == screen) {
        atomic_store(&home_rendered, true);
        ESP_LOGI(UI_TAG, "First home render completed (LVGL render-ready event)");
    }
}
bool ui_home_rendered(void){return atomic_load(&home_rendered);}
static lv_obj_t *orb,*orbit_dots[3],*weather_art,*display_test;
static bool motion_busy,motion_playing,display_test_open;
static unsigned motion_level,motion_phase,bar_values[10];
static lv_obj_t *inputs[14],*timezone_input,*weather_city_input,*weather_country_input,*location_button;
static uint8_t *image_buffer;
static bool music_open=false,setup_open=false,location_edit=false;
static unsigned previous_visual=0,previous_media=0;
static view_kind_t last_kind=VIEW_CHAT;
static char prev_status[64],prev_answer[ANSWER_MAX];
static const uint32_t bg=0x091322,panel=0x122238,raised=0x1d324b,ink=0xf1f7ff,accent=0x66e4ee,muted=0xa0b9d1,amber=0xffbb77,edge=0x2b405b,blue=0x7197ff;
static lv_color_t col(uint32_t c){return lv_color_hex(c);}
static void style(lv_obj_t*o,uint32_t c,int radius){lv_obj_set_style_bg_color(o,col(c),0);lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);lv_obj_set_style_radius(o,radius,0);lv_obj_set_style_border_width(o,0,0);lv_obj_set_style_pad_all(o,0,0);lv_obj_set_style_shadow_width(o,0,0);lv_obj_set_style_outline_width(o,0,0);lv_obj_remove_flag(o,LV_OBJ_FLAG_SCROLLABLE);}
static lv_obj_t *panel_at(lv_obj_t*p,int x,int y,int w,int h,uint32_t color,int r){lv_obj_t*o=lv_obj_create(p);style(o,color,r);lv_obj_set_pos(o,x,y);lv_obj_set_size(o,w,h);return o;}
static lv_obj_t *label(lv_obj_t*p,const char*t,int x,int y,const lv_font_t*f,uint32_t c){lv_obj_t*l=lv_label_create(p);lv_label_set_text(l,t);lv_obj_set_pos(l,x,y);lv_obj_set_style_text_color(l,col(c),0);lv_obj_set_style_text_font(l,f,0);return l;}
static void update_label(lv_obj_t*l,const char*t){if(strcmp(lv_label_get_text(l),t))lv_label_set_text(l,t);}
// These are local LVGL animations. No image downloads or extra backend are
// needed, and all objects/timers are owned by the LVGL task.
static void outline(lv_obj_t *o, uint32_t color, int width)
{
    lv_obj_set_style_border_color(o,col(color),0);
    lv_obj_set_style_border_width(o,width,0);
}
static void boot_motion_cb(lv_timer_t *timer)
{
    (void)timer;
    if(!boot_scan)return;
    unsigned phase=(unsigned)((esp_timer_get_time()/1000)%1400);
    unsigned triangle=phase<700?phase:1400-phase;
    lv_obj_set_x(boot_scan,(int32_t)(triangle*314/700));
}
bool ui_boot_splash(const char *message)
{
    if (!lvgl_port_lock(0)) return false;
    if (boot_motion_timer) { lv_timer_delete(boot_motion_timer); boot_motion_timer=NULL; }
    screen = lv_screen_active();
    lv_obj_clean(screen);
    style(screen,bg,0);
    lv_obj_set_style_bg_color(screen,col(0x102943),0);
    lv_obj_t *card=panel_at(screen,232,80,560,440,panel,30);
    outline(card,edge,1);
    lv_obj_set_style_bg_color(card,col(0x1c3450),0);
    panel_at(card,196,33,168,168,0x132d44,LV_RADIUS_CIRCLE);
    
    panel_at(card,212,49,136,136,0x244864,LV_RADIUS_CIRCLE);
    
    lv_obj_t *core_logo=panel_at(card,234,71,92,92,0x225d77,LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(core_logo,col(0x387e91),0);
    lv_obj_t *h=label(core_logo,"H",0,0,&lv_font_montserrat_48,ink);
    lv_obj_center(h);
    lv_obj_t *title=label(card,"HECTOR",0,222,&lv_font_montserrat_36,ink);
    lv_obj_set_width(title,558);
    lv_obj_set_style_text_align(title,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_t *subtitle=label(card,"LOCAL DESK AI   /   P4",0,271,&lv_font_montserrat_14,muted);
    lv_obj_set_width(subtitle,558);
    lv_obj_set_style_text_align(subtitle,LV_TEXT_ALIGN_CENTER,0);
    boot_track=panel_at(card,79,325,400,6,raised,3);
    boot_scan=panel_at(boot_track,0,0,86,6,accent,3);
    boot_status=label(card,message?message:"Starting display...",34,350,&lv_font_montserrat_14,muted);
    lv_obj_set_width(boot_status,490);
    lv_obj_set_style_text_align(boot_status,LV_TEXT_ALIGN_CENTER,0);
    boot_motion_timer=lv_timer_create(boot_motion_cb,60,NULL);
    lv_obj_invalidate(screen);
    lvgl_port_unlock();
    return true;
}
void ui_boot_status(const char *message){
 if(!boot_status||!message)return;
 if(!lvgl_port_lock(1000))return;
 update_label(boot_status,message);lv_obj_invalidate(boot_status);
 lvgl_port_unlock();
}
static void label_limit(lv_obj_t*l,int width){lv_obj_set_width(l,width);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);}
static lv_obj_t *button(lv_obj_t*p,const char*t,int x,int y,int w,int h,lv_event_cb_t cb,void*d){lv_obj_t*b=lv_button_create(p);style(b,raised,13);lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,h);outline(b,edge,1);lv_obj_set_style_bg_color(b,col(0x345975),LV_STATE_PRESSED);lv_obj_set_style_border_color(b,col(accent),LV_STATE_PRESSED);lv_obj_set_style_bg_opa(b,LV_OPA_50,LV_STATE_DISABLED);lv_obj_t*l=lv_label_create(b);lv_label_set_text(l,t);lv_obj_set_style_text_font(l,h<40?&lv_font_montserrat_14:&lv_font_montserrat_20,0);lv_obj_set_style_text_color(l,col(ink),0);lv_obj_center(l);if(cb)lv_obj_add_event_cb(b,cb,LV_EVENT_CLICKED,d);return b;}
static void hidden(lv_obj_t*o,bool hide){if(!o)return;if(hide)lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);else lv_obj_remove_flag(o,LV_OBJ_FLAG_HIDDEN);}
static void disabled(lv_obj_t*o,bool state){if(!o)return;if(state)lv_obj_add_state(o,LV_STATE_DISABLED);else lv_obj_remove_state(o,LV_STATE_DISABLED);}
static void display_context(void)
{
    hidden(musicbox,!music_open);
    hidden(chatbox,music_open||last_kind!=VIEW_CHAT);
    hidden(visualbox,music_open||last_kind==VIEW_CHAT);
    const char *title=music_open?"MUSIC LIBRARY":last_kind==VIEW_CHAT?"CONVERSATION":last_kind==VIEW_CLOCK?"LOCAL TIME":last_kind==VIEW_WEATHER?"WEATHER / 24H":last_kind==VIEW_PICTURE?"PICTURES":"LIVE DASHBOARD";
    update_label(context_title,title);
    update_label(music_toggle_label,music_open?"Close":"Library");
    hidden(location_button,music_open||last_kind!=VIEW_WEATHER);

}
static void show_chat(void){music_open=false;display_context();}
static void on_job(lv_event_t*e){job_kind_t j=(job_kind_t)(intptr_t)lv_event_get_user_data(e);if(j==JOB_VOICE||j==JOB_VISION||j==JOB_WEATHER||j==JOB_CLOCK||j==JOB_DASHBOARD||j==JOB_YES||j==JOB_NO||j==JOB_CLEAR)show_chat();submit(j,NULL);}
static void on_music(lv_event_t*e){(void)e;music_open=!music_open;display_context();if(music_open){static media_view_t m;media_read(&m);if(!m.count)submit(JOB_LIBRARY,"tracks:0");}}
static void on_library(lv_event_t*e){intptr_t k=(intptr_t)lv_event_get_user_data(e);music_open=true;display_context();if(k==LIB_SD)submit(JOB_SD,NULL);else submit(JOB_LIBRARY,k==LIB_PLAYLISTS?"playlists:0":"tracks:0");}
static void on_page(lv_event_t*e){static media_view_t m;media_read(&m);if(m.kind==LIB_SD)return;int delta=(int)(intptr_t)lv_event_get_user_data(e);int offset=(int)m.offset+delta*MEDIA_MAX;if(offset<0||(unsigned)offset>=m.total)return;char p[32];snprintf(p,sizeof p,"%s:%d",m.kind==LIB_PLAYLISTS?"playlists":"tracks",offset);submit(JOB_LIBRARY,p);}
static void on_track(lv_event_t*e){char b[12];snprintf(b,sizeof b,"%u",(unsigned)(uintptr_t)lv_event_get_user_data(e));submit(JOB_SELECT,b);}
static void on_play(lv_event_t*e){(void)e;submit(media_active()?JOB_PAUSE:JOB_RESUME,NULL);}
static void hide_keyboard(void){if(!keyboard||!fields)return;lv_keyboard_set_textarea(keyboard,NULL);hidden(keyboard,true);lv_obj_set_height(fields,414);}
static void focus(lv_event_t*e){lv_obj_t*ta=lv_event_get_target(e);lv_keyboard_set_textarea(keyboard,ta);hidden(keyboard,false);lv_obj_set_height(fields,185);lv_obj_scroll_to_view(ta,LV_ANIM_OFF);}
static void key_event(lv_event_t*e){lv_event_code_t c=lv_event_get_code(e);if(c==LV_EVENT_READY||c==LV_EVENT_CANCEL)hide_keyboard();}
static bool is_busy(void){char state[64];static char answer[ANSWER_MAX];bool b;state_read(state,answer,&b);return b;}
static void show_home(lv_event_t*e){(void)e;hide_keyboard();setup_open=false;location_edit=false;display_test_open=false;if(display_test)hidden(display_test,true);hidden(setup,true);hidden(home,false);wake_suspend(false);}
static void switch_set(lv_obj_t*o,bool value){if(value)lv_obj_add_state(o,LV_STATE_CHECKED);else lv_obj_remove_state(o,LV_STATE_CHECKED);}
static void show_settings(lv_event_t*e)
{
    (void)e;
    if(is_busy())return;
    if(!create_settings_ui()){
        report("ERROR","Settings unavailable: insufficient graphics memory. See UART log.",false);
        return;
    }
    wake_suspend(true);
    hide_keyboard();
    location_edit=false;
    settings_t cfg;
    settings_get(&cfg);
    const char*vals[]={
        cfg.ssid,cfg.password,cfg.host,cfg.port,cfg.token,cfg.chat,cfg.vision,
        cfg.stt,cfg.tts,cfg.voice,cfg.wake_phrase,cfg.companion_host,
        cfg.companion_token,cfg.weather_host
    };
    for(int i=0;i<14;i++)lv_textarea_set_text(inputs[i],vals[i]);
    lv_textarea_set_text(weather_city_input,cfg.weather_city);
    lv_textarea_set_text(weather_country_input,cfg.weather_country);
    lv_textarea_set_text(timezone_input,cfg.timezone);
    lv_slider_set_value(volume_slider,cfg.volume,LV_ANIM_OFF);
    lv_slider_set_value(brightness_slider,cfg.brightness,LV_ANIM_OFF);
    switch_set(speak_switch,cfg.speak);
    switch_set(lang_switch,cfg.polish);
    switch_set(wake_switch,cfg.wake_enabled);
    lv_label_set_text(form_info,"Weather needs only Wi-Fi and a location. A local station IP is optional.");
    char ap[180];
    setup_ap_describe(ap,sizeof ap);
    lv_label_set_text(ap_status_label,ap);
    setup_open=true;
    display_test_open=false;
    if(display_test)hidden(display_test,true);
    hidden(home,true);
    hidden(setup,false);
    lv_obj_scroll_to_y(fields,0,LV_ANIM_OFF);
}
static void close_display_test(lv_event_t *e)
{
    (void)e;
    display_test_open=false;
    hidden(display_test,true);
    hidden(setup,false);
}
static void open_display_test(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
    if(!display_test){
        if(!ui_memory_available("display check")){lv_label_set_text(form_info,"Display check unavailable: insufficient graphics memory.");return;}
        create_display_test();
    }
    display_test_open=true;
    hidden(setup,true);
    hidden(display_test,false);
}
static void create_display_test(void)
{
    display_test=panel_at(screen,0,0,1024,600,bg,0);
    label(display_test,"DISPLAY CHECK",24,22,&lv_font_montserrat_28,ink);
    label(display_test,"Native RGB888 / each tile should be a clean solid color",26,66,&lv_font_montserrat_14,muted);
    static const uint32_t colors[]={0xff0000,0x00ff00,0x0000ff,0xffffff,0x000000,0x808080};
    static const char *names[]={"RED","GREEN","BLUE","WHITE","BLACK","GRAY"};
    for(int i=0;i<6;i++){
        int x=24+(i%3)*328,y=106+(i/3)*179;
        lv_obj_t *tile=panel_at(display_test,x,y,320,165,panel,14);
        panel_at(tile,8,8,304,120,colors[i],4);
        lv_obj_t *l=label(tile,names[i],0,136,&lv_font_montserrat_14,ink);
        lv_obj_set_width(l,320);
        lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    }
    label(display_test,"Look for wrong colors, grain, stripes or a repeating pattern.",24,491,&lv_font_montserrat_20,muted);
    button(display_test,"Back to settings",745,530,255,50,close_display_test,NULL);
    hidden(display_test,true);
    ui_heap_checkpoint("display check created");
}
static void on_setup_ap(lv_event_t *e)
{
    (void)e;
    if(is_busy())return;
    bool was_on=setup_ap_active();
    if(submit(JOB_SETUP_AP,NULL)){
        lv_label_set_text(form_info,was_on?"Stopping the setup access point...":"Starting the setup access point...");
    }
}
static void show_location(lv_event_t*e){(void)e;if(is_busy())return;show_settings(NULL);if(setup_open){location_edit=true;lv_obj_scroll_to_view(weather_city_input,LV_ANIM_OFF);}}
static void save(lv_event_t*e)
{
    (void)e;
    if(is_busy())return;
    hide_keyboard();
    settings_t c,original;
    settings_get(&c);
    memcpy(&original,&c,sizeof c);
    char*dest[]={
        c.ssid,c.password,c.host,c.port,c.token,c.chat,c.vision,c.stt,c.tts,
        c.voice,c.wake_phrase,c.companion_host,c.companion_token,c.weather_host,
        c.weather_city,c.weather_country,c.timezone
    };
    size_t sizes[]={
        sizeof c.ssid,sizeof c.password,sizeof c.host,sizeof c.port,sizeof c.token,
        sizeof c.chat,sizeof c.vision,sizeof c.stt,sizeof c.tts,sizeof c.voice,
        sizeof c.wake_phrase,sizeof c.companion_host,sizeof c.companion_token,
        sizeof c.weather_host,sizeof c.weather_city,sizeof c.weather_country,
        sizeof c.timezone
    };
    for(int i=0;i<17;i++){
        const char*t=lv_textarea_get_text(i<14?inputs[i]:i==14?weather_city_input:i==15?weather_country_input:timezone_input);
        if(strlen(t)>=sizes[i]){
            lv_label_set_text(form_info,"Field is too long in UTF-8 bytes.");
            return;
        }
        snprintf(dest[i],sizes[i],"%s",t);
    }
    c.volume=lv_slider_get_value(volume_slider);
    c.brightness=lv_slider_get_value(brightness_slider);
    c.speak=lv_obj_has_state(speak_switch,LV_STATE_CHECKED);
    c.polish=lv_obj_has_state(lang_switch,LV_STATE_CHECKED);
    c.wake_enabled=lv_obj_has_state(wake_switch,LV_STATE_CHECKED);
    if(!settings_save(&c)){
        lv_label_set_text(form_info,"Check Wi-Fi, private addresses, weather city, country code, time zone and models.");
        return;
    }
    bool weather_only=false;
    if(location_edit&&wifi_ready()){
        settings_t compare;
        memcpy(&compare,&c,sizeof c);
        memcpy(compare.weather_city,original.weather_city,sizeof compare.weather_city);
        memcpy(compare.weather_country,original.weather_country,sizeof compare.weather_country);
        memcpy(compare.weather_host,original.weather_host,sizeof compare.weather_host);
        weather_only=memcmp(&compare,&original,sizeof compare)==0;
    }
    show_home(NULL);
    submit(weather_only?JOB_WEATHER:JOB_CONNECT,NULL);
}
static lv_obj_t *field(lv_obj_t*p,const char*name,int x,int y,int max,bool secret){label(p,name,x,y,&lv_font_montserrat_14,muted);lv_obj_t*t=lv_textarea_create(p);lv_obj_set_pos(t,x,y+21);lv_obj_set_size(t,445,43);lv_textarea_set_one_line(t,true);lv_textarea_set_max_length(t,max);lv_textarea_set_password_mode(t,secret);lv_obj_set_style_text_font(t,&lv_font_montserrat_20,0);lv_obj_set_style_text_color(t,col(ink),0);lv_obj_set_style_bg_color(t,col(bg),0);lv_obj_set_style_border_color(t,col(raised),0);lv_obj_set_style_border_width(t,1,0);lv_obj_add_event_cb(t,focus,LV_EVENT_FOCUSED,NULL);lv_obj_add_event_cb(t,focus,LV_EVENT_CLICKED,NULL);return t;}
static void cloud_shape(lv_obj_t*p,int x,int y,uint32_t color){
 panel_at(p,x+2,y+22,92,34,color,17);panel_at(p,x+18,y+9,42,42,color,LV_RADIUS_CIRCLE);panel_at(p,x+45,y,47,47,color,LV_RADIUS_CIRCLE);
}
static void weather_icon(lv_obj_t*p,weather_icon_t kind){
 const uint32_t sun=0xffc767,cloud=0xc9dcec,drop=0x65bdf5,night=0xc0cef1;
 if(kind==WX_SUN||kind==WX_PARTLY){
  int x=kind==WX_PARTLY?26:40,y=kind==WX_PARTLY?14:22;
  panel_at(p,x,y,54,54,sun,LV_RADIUS_CIRCLE);
  panel_at(p,x+25,y-13,4,10,sun,2);panel_at(p,x+25,y+57,4,10,sun,2);panel_at(p,x-13,y+25,10,4,sun,2);panel_at(p,x+57,y+25,10,4,sun,2);
  if(kind==WX_PARTLY)cloud_shape(p,26,43,cloud);
 }else if(kind==WX_NIGHT){panel_at(p,39,22,62,62,night,LV_RADIUS_CIRCLE);panel_at(p,59,12,56,56,0x233d57,LV_RADIUS_CIRCLE);panel_at(p,26,27,6,6,sun,3);panel_at(p,105,73,4,4,sun,2);}
 else if(kind==WX_UNKNOWN){label(p,"?",48,25,&lv_font_montserrat_48,muted);}
 else{
  cloud_shape(p,20,20,cloud);
  if(kind==WX_RAIN||kind==WX_STORM){for(int i=0;i<3;i++){panel_at(p,33+i*25,81+(i%2)*8,5,14,drop,3);}if(kind==WX_STORM){panel_at(p,76,71,7,24,sun,3);panel_at(p,69,87,14,6,sun,2);}}
  if(kind==WX_SNOW){for(int i=0;i<3;i++){int x=33+i*25,y=83+(i%2)*7;panel_at(p,x,y+5,16,3,cloud,2);panel_at(p,x+6,y,3,13,cloud,2);}}
  if(kind==WX_FOG){for(int i=0;i<3;i++)panel_at(p,25+(i%2)*13,80+i*9,85-(i%2)*13,3,muted,2);}
 }
}
static void weather_view(const weather_t*w){
 char b[120],part[64];
 if(!w->available){
  label_limit(label(visualbox,w->city,2,0,&lv_font_montserrat_20,ink),580);
  lv_obj_t*notice=panel_at(visualbox,0,45,588,160,raised,14);weather_icon(notice,WX_UNKNOWN);
  label(notice,"Weather unavailable",145,25,&lv_font_montserrat_28,ink);
  lv_obj_t*help=label(notice,"Tap Location to edit the city or station.\nCheck Wi-Fi and Internet time.\nTap Weather to retry.",145,72,&lv_font_montserrat_14,muted);lv_obj_set_width(help,425);lv_label_set_long_mode(help,LV_LABEL_LONG_WRAP);return;
 }
 const char *source=w->station?"Local station":w->fallback?"Open-Meteo / station fallback":"Open-Meteo";
 snprintf(b,sizeof b,"%s%s",source,w->stale?" / STALE":"");label_limit(label(visualbox,b,2,0,&lv_font_montserrat_14,w->stale?amber:muted),580);
 lv_obj_t*hero=panel_at(visualbox,0,22,588,112,raised,14);
 lv_obj_set_style_bg_color(hero,col(0x244762),0);
 weather_art=panel_at(hero,0,0,140,109,raised,0);
 lv_obj_set_style_bg_opa(weather_art,LV_OPA_TRANSP,0);
 weather_icon(weather_art,w->icon);
 label_limit(label(hero,w->city,145,7,&lv_font_montserrat_20,ink),425);
 snprintf(b,sizeof b,"%.1f C",w->temperature);label(hero,b,145,31,&lv_font_montserrat_36,ink);
 label_limit(label(hero,weather_condition(w->icon),146,79,&lv_font_montserrat_14,accent),205);
 b[0]=0;if(w->pressure_valid){snprintf(part,sizeof part,"%.0f hPa  ",w->pressure);strncat(b,part,sizeof b-strlen(b)-1);}if(w->aqi_valid){snprintf(part,sizeof part,"AQI %d",w->aqi);strncat(b,part,sizeof b-strlen(b)-1);}if(w->humidity_valid){snprintf(part,sizeof part,"%.0f%% RH",w->humidity);strncat(b,part,sizeof b-strlen(b)-1);}label_limit(label(hero,b,370,38,&lv_font_montserrat_14,muted),208);
 if(w->wind_valid){snprintf(b,sizeof b,"Wind %.0f km/h",w->wind);label_limit(label(hero,b,370,60,&lv_font_montserrat_14,muted),208);}if(w->feels_valid){snprintf(b,sizeof b,"Feels %.0f C",w->feels);label_limit(label(hero,b,370,w->wind_valid?81:60,&lv_font_montserrat_14,muted),208);}
 label_limit(label(visualbox,"NEXT 24 HOURS / 3H INTERVALS",2,143,&lv_font_montserrat_14,muted),360);label_limit(label(visualbox,w->stamp,372,143,&lv_font_montserrat_14,muted),212);
 for(unsigned i=0;i<WEATHER_POINTS;i++){
  const weather_point_t*f=&w->points[i];lv_obj_t*tile=panel_at(visualbox,i*74,166,68,124,raised,10);
  if (f->valid) { snprintf(b, sizeof b, "%02u:00", f->hour); }
  else { snprintf(b, sizeof b, "--:--"); }
  lv_obj_t*l=label(tile,b,0,9,&lv_font_montserrat_14,muted);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if (f->valid) { snprintf(b, sizeof b, "%.0f C", f->temperature); }
  else { snprintf(b, sizeof b, "--"); }
  l=label(tile,b,0,35,&lv_font_montserrat_20,ink);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if (f->rain_valid) { snprintf(b, sizeof b, "P %u%%", f->rain); }
  else { snprintf(b, sizeof b, "P --"); }
  l=label(tile,b,0,73,&lv_font_montserrat_14,0x65bdf5);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if(f->rain_valid){lv_obj_t*bar=lv_bar_create(tile);lv_obj_set_pos(bar,8,101);lv_obj_set_size(bar,52,5);lv_bar_set_range(bar,0,100);lv_bar_set_value(bar,f->rain,LV_ANIM_OFF);lv_obj_set_style_bg_color(bar,col(0x304960),0);lv_obj_set_style_bg_color(bar,col(0x65bdf5),LV_PART_INDICATOR);}
 }
}
static void render_visual(const visual_t*v){bool preserve_music=music_open&&last_kind==VIEW_WEATHER&&v->kind==VIEW_WEATHER;weather_art=NULL;lv_obj_clean(visualbox);bigclock=NULL;canvas=NULL;last_kind=v->kind;if(v->kind==VIEW_CARDS){label_limit(label(visualbox,v->title,2,0,&lv_font_montserrat_14,muted),580);for(unsigned i=0;i<v->count&&i<6;i++){lv_obj_t*p=panel_at(visualbox,(i%2)*298,26+(i/2)*85,286,76,raised,12);label_limit(label(p,v->cards[i].label,12,8,&lv_font_montserrat_14,muted),262);label_limit(label(p,v->cards[i].value,12,29,&lv_font_montserrat_20,ink),262);if(v->cards[i].percent>=0){lv_obj_t*b=lv_bar_create(p);lv_obj_set_pos(b,12,61);lv_obj_set_size(b,262,5);lv_bar_set_range(b,0,100);lv_bar_set_value(b,v->cards[i].percent,LV_ANIM_OFF);lv_obj_set_style_bg_color(b,col(accent),LV_PART_INDICATOR);}}}else if(v->kind==VIEW_WEATHER){weather_view(&v->weather);}else if(v->kind==VIEW_CLOCK){bigclock=label(visualbox,"--:--",0,80,&lv_font_montserrat_48,accent);lv_obj_set_width(bigclock,588);lv_obj_set_style_text_align(bigclock,LV_TEXT_ALIGN_CENTER,0);lv_obj_t*d=label(visualbox,"LOCAL TIME",0,145,&lv_font_montserrat_20,muted);lv_obj_set_width(d,588);lv_obj_set_style_text_align(d,LV_TEXT_ALIGN_CENTER,0);}else if(v->kind==VIEW_PICTURE&&image_buffer){canvas=lv_canvas_create(visualbox);lv_canvas_set_buffer(canvas,image_buffer,PIC_W,PIC_H,LV_COLOR_FORMAT_RGB565);lv_obj_set_pos(canvas,0,0);}if(!preserve_music)music_open=false;display_context();}
static void render_library(const media_view_t*m){lv_obj_clean(musiclist);char info[96];snprintf(info,sizeof info,"%s  |  %u-%u of %u",m->kind==LIB_SD?(m->sd_ready?"SD card":"No SD card"):m->kind==LIB_PLAYLISTS?"Playlists":"Network tracks",m->count?m->offset+1:0,m->offset+m->count,m->total);lv_label_set_text(list_info,info);if(!m->count){label(musiclist,"No items. Choose a source or check Settings.",8,8,&lv_font_montserrat_20,muted);return;}for(unsigned i=0;i<m->count;i++){lv_obj_t*b=button(musiclist,"",0,i*47,568,43,on_track,(void*)(uintptr_t)i);lv_obj_t*l=lv_obj_get_child(b,0);lv_obj_set_width(l,536);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);lv_obj_align(l,LV_ALIGN_LEFT_MID,14,0);lv_label_set_text(l,m->items[i]);}}
static void timer_cb(lv_timer_t*t){(void)t;char s[64];static char a[ANSWER_MAX];bool b;state_read(s,a,&b);if(strcmp(s,prev_status)){lv_label_set_text(status,s);strcpy(prev_status,s);uint32_t color=!strcmp(s,"ERROR")||!strcmp(s,"OFFLINE")||!strcmp(s,"TOUCH OFFLINE")?amber:!strcmp(s,"LISTENING")||!strcmp(s,"CAMERA ACTIVE")?0x60efb7:!strcmp(s,"THINKING")||!strcmp(s,"TRANSCRIBING")?blue:accent;lv_obj_set_style_text_color(status,col(color),0);lv_obj_set_style_bg_color(ring,col(color),0);for(int i=0;i<3;i++)lv_obj_set_style_bg_color(orbit_dots[i],col(i==2?blue:color),0);}if(strcmp(a,prev_answer)){lv_label_set_text(result,a);strcpy(prev_answer,a);lv_obj_scroll_to_y(lv_obj_get_parent(result),0,LV_ANIM_OFF);}bool pending=confirmation_pending();hidden(yesbtn,!pending);hidden(nobtn,!pending);disabled(yesbtn,b);disabled(nobtn,b);disabled(talkbtn,b);disabled(visionbtn,b);disabled(connect_button,b);
 static media_view_t m;media_read(&m);if(m.revision!=previous_media){previous_media=m.revision;render_library(&m);}update_label(music_title,m.title[0]?m.title:"No track selected");char stat[156];if(m.error[0])snprintf(stat,sizeof stat,"%s",m.error);else snprintf(stat,sizeof stat,"%s  |  %02u:%02u%s",m.active?"PLAYING":m.paused?"PAUSED":"STOPPED",m.position/60,m.position%60,m.sd_ready?"  |  SD ready":"");update_label(music_status,stat);update_label(lv_obj_get_child(music_toggle,0),m.active?"Pause":"Play");motion_busy=b;motion_playing=m.active;motion_level=m.level>100?100:m.level;settings_t cfg;settings_get(&cfg);char wake[100];snprintf(wake,sizeof wake,"%s",m.active?"WAKE OFF DURING MUSIC":setup_open?"MIC DISABLED IN SETTINGS":b?"WAKE SUSPENDED":cfg.wake_enabled?"WAKE MODE ENABLED":"PUSH TO TALK");update_label(wake_label,wake);
 static visual_t v;visual_read(&v,image_buffer,previous_visual);if(v.revision!=previous_visual){previous_visual=v.revision;render_visual(&v);}if(pending){if(music_open){music_open=false;display_context();}if(last_kind!=VIEW_CHAT){last_kind=VIEW_CHAT;display_context();}}char clock[20],timer[32];clock_text(clock,sizeof clock);timer_text(timer,sizeof timer);update_label(clock_label,clock);update_label(timer_label,timer);if(bigclock)update_label(bigclock,clock);if(setup_open&&ap_status_label){char ap[180];setup_ap_describe(ap,sizeof ap);update_label(ap_status_label,ap);}}
// 20 Hz bounded motion. Only the small orb, weather illustration and music
// bars change. Service polling remains at 150 ms, avoiding large copies at
// animation frequency. Bar heights are amplitude-derived, not FFT bins.
static void motion_cb(lv_timer_t *timer)
{
    (void)timer;
    if(setup_open||display_test_open)return;
    motion_phase=(motion_phase+(motion_busy?6U:3U))%360U;
    for(unsigned i=0;i<3;i++){
        int angle=(int)((motion_phase+i*120U)%360U);
        int radius=i==2?75:83;
        // LVGL's fixed-point sine has an amplitude of 32767.
        int x=97+(int)((int32_t)lv_trigo_sin((int16_t)(angle+90))*radius/32767);
        int y=97+(int)((int32_t)lv_trigo_sin((int16_t)angle)*radius/32767);
        int half=i==0?6:i==1?4:3;
        lv_obj_set_pos(orbit_dots[i],x-half,y-half);
    }
    unsigned t=motion_phase<180?motion_phase:360-motion_phase;
    if(weather_art&&!music_open&&last_kind==VIEW_WEATHER){
        lv_obj_set_y(weather_art,(int32_t)(t/60));
    }
    for(unsigned i=0;i<10;i++){
        unsigned wave=(motion_phase*2U+i*37U)%360U;
        if(wave>180U)wave=360U-wave;
        unsigned target=motion_playing?motion_level*(45U+wave*70U/180U)/100U:0;
        if(target>100)target=100;
        unsigned old=bar_values[i];
        unsigned next=old<target?old+(target-old+2)/3:old>target?old-(old-target+2)/3:old;
        if(next!=old){bar_values[i]=next;lv_bar_set_value(bars[i],(int32_t)next,LV_ANIM_OFF);}
    }
}
bool ui_init(void){
 if(!lvgl_port_lock(1000))return false;
 if(!ui_memory_available("home creation")){lvgl_port_unlock();return false;}
 lv_obj_t *splash=lv_screen_active();
 // Build on an inactive screen. The splash remains visible until home is ready.
 screen=lv_obj_create(NULL);
 if(!screen){screen=splash;lvgl_port_unlock();return false;}
 ui_heap_checkpoint("home creation started");
style(screen,bg,0);home=panel_at(screen,0,0,1024,600,bg,0);lv_obj_set_style_bg_color(home,col(0x12253b),0);image_buffer=heap_caps_aligned_alloc(64,PIC_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 lv_obj_t*brand=panel_at(home,24,20,48,48,0x235b75,14);lv_obj_set_style_bg_color(brand,col(0x368ba0),0);outline(brand,accent,1);lv_obj_t*mark=label(brand,"H",0,0,&lv_font_montserrat_28,ink);lv_obj_center(mark);
 label(home,"Hector",83,15,&lv_font_montserrat_36,ink);label(home,"LOCAL DESK AI",85,57,&lv_font_montserrat_14,muted);clock_label=label(home,"--:--",252,17,&lv_font_montserrat_36,accent);timer_label=label(home,"No timer",254,58,&lv_font_montserrat_14,muted);label_limit(timer_label,164);button(home,"Clock",405,23,126,48,on_job,(void*)JOB_CLOCK);button(home,"Weather",539,23,138,48,on_job,(void*)JOB_WEATHER);button(home,"Dashboard",685,23,150,48,on_job,(void*)JOB_DASHBOARD);button(home,"Settings",843,23,157,48,show_settings,NULL);
 lv_obj_t*left=panel_at(home,24,90,322,366,panel,22);
 lv_obj_set_style_bg_color(left,col(0x1a324b),0);outline(left,edge,1);
 label(left,"VOICE ASSISTANT",20,15,&lv_font_montserrat_14,muted);
 panel_at(left,270,18,8,8,accent,4);label(left,"AI",284,13,&lv_font_montserrat_14,accent);
 orb=panel_at(left,64,35,194,194,panel,0);lv_obj_set_style_bg_opa(orb,LV_OPA_TRANSP,0);
 ring=panel_at(orb,11,11,172,172,accent,LV_RADIUS_CIRCLE);
 panel_at(orb,14,14,166,166,0x11283e,LV_RADIUS_CIRCLE);
 panel_at(orb,24,24,146,146,0x203d59,LV_RADIUS_CIRCLE);
 panel_at(orb,39,39,116,116,0x25445f,LV_RADIUS_CIRCLE);
 core=panel_at(orb,50,50,94,94,0x286980,LV_RADIUS_CIRCLE);lv_obj_set_style_bg_color(core,col(0x337c91),0);
 lv_obj_t*l=label(core,"H",0,0,&lv_font_montserrat_48,ink);lv_obj_center(l);
 orbit_dots[0]=panel_at(orb,174,90,12,12,accent,LV_RADIUS_CIRCLE);
 orbit_dots[1]=panel_at(orb,44,165,8,8,accent,LV_RADIUS_CIRCLE);
 orbit_dots[2]=panel_at(orb,57,28,6,6,blue,LV_RADIUS_CIRCLE);
 status=label(left,"BOOT",14,225,&lv_font_montserrat_20,accent);lv_obj_set_width(status,292);lv_obj_set_style_text_align(status,LV_TEXT_ALIGN_CENTER,0);
 wake_label=label(left,"PUSH TO TALK",14,252,&lv_font_montserrat_14,muted);lv_obj_set_width(wake_label,292);lv_obj_set_style_text_align(wake_label,LV_TEXT_ALIGN_CENTER,0);
 talkbtn=button(left,"Talk to Hector",16,279,288,46,on_job,(void*)JOB_VOICE);lv_obj_set_style_bg_color(talkbtn,col(0x17606b),0);outline(talkbtn,0x3c9ba8,1);
 visionbtn=button(left,"Camera",16,332,140,31,on_job,(void*)JOB_VISION);button(left,"Health",164,332,140,31,on_job,(void*)JOB_HEALTH);
 ui_heap_checkpoint("assistant card created");
 context=panel_at(home,362,90,638,366,panel,22);outline(context,edge,1);context_title=label(context,"CONVERSATION",23,16,&lv_font_montserrat_14,accent);panel_at(context,24,42,588,1,edge,0);location_button=button(context,"Location",387,8,126,36,show_location,NULL);hidden(location_button,true);button(context,"Clear",523,8,90,36,on_job,(void*)JOB_CLEAR);
 chatbox=panel_at(context,24,54,590,294,panel,0);lv_obj_t*scroll=panel_at(chatbox,0,0,590,224,panel,0);lv_obj_add_flag(scroll,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(scroll,LV_DIR_VER);result=label(scroll,"Initializing Hector.",0,0,&lv_font_montserrat_28,ink);lv_obj_set_width(result,568);lv_label_set_long_mode(result,LV_LABEL_LONG_WRAP);yesbtn=button(chatbox,"YES",0,237,283,50,on_job,(void*)JOB_YES);lv_obj_set_style_bg_color(yesbtn,col(0x17606b),0);nobtn=button(chatbox,"NO",300,237,283,50,on_job,(void*)JOB_NO);hidden(yesbtn,true);hidden(nobtn,true);
 visualbox=panel_at(context,24,54,588,294,panel,0);hidden(visualbox,true);
 musicbox=panel_at(context,24,54,590,294,panel,0);button(musicbox,"Songs",0,0,132,42,on_library,(void*)LIB_TRACKS);button(musicbox,"Playlists",140,0,150,42,on_library,(void*)LIB_PLAYLISTS);button(musicbox,"microSD",298,0,145,42,on_library,(void*)LIB_SD);button(musicbox,"<",451,0,63,42,on_page,(void*)(intptr_t)-1);button(musicbox,">",522,0,63,42,on_page,(void*)(intptr_t)1);list_info=label(musicbox,"Choose a source",3,50,&lv_font_montserrat_14,muted);musiclist=panel_at(musicbox,0,76,588,216,panel,0);lv_obj_add_flag(musiclist,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(musiclist,LV_DIR_VER);hidden(musicbox,true);
 ui_heap_checkpoint("context cards created");
 lv_obj_t*dock=panel_at(home,24,470,976,108,panel,22);lv_obj_set_style_bg_color(dock,col(0x1a3047),0);outline(dock,edge,1);
 lv_obj_t*art=panel_at(dock,16,20,64,64,0x274763,15);lv_obj_set_style_bg_color(art,col(0x3a6289),0);lv_obj_t*note=label(art,LV_SYMBOL_AUDIO,0,0,&lv_font_montserrat_28,accent);lv_obj_center(note);
 label(dock,"NOW PLAYING",95,11,&lv_font_montserrat_14,muted);music_title=label(dock,"No track selected",94,33,&lv_font_montserrat_20,ink);label_limit(music_title,286);music_status=label(dock,"STOPPED",95,63,&lv_font_montserrat_14,muted);label_limit(music_status,285);
 for(int i=0;i<10;i++){bars[i]=lv_bar_create(dock);lv_obj_set_pos(bars[i],388+i*11,25);lv_obj_set_size(bars[i],7,60);lv_bar_set_range(bars[i],0,100);lv_bar_set_value(bars[i],0,LV_ANIM_OFF);lv_obj_set_style_bg_color(bars[i],col(raised),0);lv_obj_set_style_bg_color(bars[i],col(i<5?accent:blue),LV_PART_INDICATOR);lv_obj_set_style_radius(bars[i],4,LV_PART_INDICATOR);}
 button(dock,"Prev",512,24,78,60,on_job,(void*)JOB_PREVIOUS);music_toggle=button(dock,"Play",598,24,122,60,on_play,NULL);lv_obj_set_style_bg_color(music_toggle,col(0x225d70),0);outline(music_toggle,0x3c8d9b,1);button(dock,"Next",728,24,78,60,on_job,(void*)JOB_NEXT);lv_obj_t*lib=button(dock,"Library",814,24,144,60,on_music,NULL);music_toggle_label=lv_obj_get_child(lib,0);
 ui_heap_checkpoint("music dock created");
 if(lv_mem_test()!=LV_RESULT_OK){
     ESP_LOGE(UI_TAG,"LVGL heap integrity failure before loading home");
     lv_obj_delete(screen);screen=splash;
     heap_caps_free(image_buffer);image_buffer=NULL;
     lvgl_port_unlock();return false;
 }
 if(boot_motion_timer){lv_timer_delete(boot_motion_timer);boot_motion_timer=NULL;}
 boot_status=NULL;boot_scan=NULL;boot_track=NULL;
 atomic_store(&home_rendered,false);
 lv_display_add_event_cb(lv_display_get_default(),home_render_event,LV_EVENT_RENDER_READY,NULL);
 lv_screen_load(screen);
 lv_obj_delete(splash);
 lv_timer_create(timer_cb,150,NULL);
 lv_timer_create(motion_cb,50,NULL);
 lv_obj_invalidate(screen);
 ui_heap_checkpoint("home loaded; settings deferred");
 lvgl_port_unlock();return true;
}

// Settings and its keyboard are not allocated until explicitly opened.
static bool create_settings_ui(void)
{
    if(setup)return true;
    if(!ui_memory_available("settings creation"))return false;
    setup=panel_at(screen,0,0,1024,600,bg,0);
    lv_obj_set_style_bg_color(setup,col(0x12253b),0);
    label(setup,"Hector / Settings",24,12,&lv_font_montserrat_28,ink);
    form_info=label(setup,"",24,50,&lv_font_montserrat_14,muted);
    lv_obj_set_width(form_info,976);
    ap_status_label=label(setup,"",24,72,&lv_font_montserrat_14,accent);
    lv_obj_set_width(ap_status_label,976);
    fields=panel_at(setup,24,100,976,414,panel,12);
    lv_obj_add_flag(fields,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(fields,LV_DIR_VER);
    lv_obj_set_style_pad_all(fields,12,0);
    const char*fn[]={
        "Wi-Fi SSID","Wi-Fi password","LocalAI IPv4 (optional for weather)","Port",
        "LocalAI API token (optional)","Chat model ID","Vision model ID","STT model ID",
        "TTS model ID","Voice ID","Wake phrase (default Hey Hector)",
        "Companion IPv4 (blank = LocalAI host)","Companion token (port 8090)",
        "Weather station IPv4 (optional, port 80)","Weather city or postal code",
        "Weather country (PL, DE, blank = any)","Time zone (POSIX)"
    };
    int limits[]={32,64,15,5,127,95,95,95,95,63,47,15,127,15,63,2,79};
    for(int i=0;i<17;i++){
        lv_obj_t*t=field(fields,fn[i],i%2?480:8,(i/2)*76,limits[i],i==1||i==4||i==12);
        if(i<14)inputs[i]=t;
        else if(i==14)weather_city_input=t;
        else if(i==15)weather_country_input=t;
        else timezone_input=t;
    }
    label(fields,"Volume",8,690,&lv_font_montserrat_14,muted);
    volume_slider=lv_slider_create(fields);
    lv_obj_set_pos(volume_slider,8,721);
    lv_obj_set_width(volume_slider,420);
    lv_slider_set_range(volume_slider,0,100);
    label(fields,"Brightness",480,690,&lv_font_montserrat_14,muted);
    brightness_slider=lv_slider_create(fields);
    lv_obj_set_pos(brightness_slider,480,721);
    lv_obj_set_width(brightness_slider,420);
    lv_slider_set_range(brightness_slider,10,100);
    label(fields,"Speak replies",8,765,&lv_font_montserrat_20,ink);
    speak_switch=lv_switch_create(fields);
    lv_obj_set_pos(speak_switch,210,763);
    label(fields,"Polish STT / replies",480,765,&lv_font_montserrat_20,ink);
    lang_switch=lv_switch_create(fields);
    lv_obj_set_pos(lang_switch,746,763);
    label(fields,"Enable wake phrase",8,819,&lv_font_montserrat_20,ink);
    wake_switch=lv_switch_create(fields);
    lv_obj_set_pos(wake_switch,250,817);
    label(fields,"Off while playing music or in Settings",480,824,&lv_font_montserrat_14,muted);
    button(setup,"Back",24,530,160,50,show_home,NULL);
    button(setup,"Display check",198,530,190,50,open_display_test,NULL);
    button(setup,"Toggle setup AP",402,530,250,50,on_setup_ap,NULL);
    connect_button=button(setup,"Save & Connect",666,530,334,50,save,NULL);
    hidden(setup,true);
    keyboard=lv_keyboard_create(screen);
    lv_obj_set_size(keyboard,1024,285);
    lv_obj_align(keyboard,LV_ALIGN_BOTTOM_MID,0,0);
    lv_obj_add_event_cb(keyboard,key_event,LV_EVENT_ALL,NULL);
    hidden(keyboard,true);
    ui_heap_checkpoint("settings created");
    return true;
}
