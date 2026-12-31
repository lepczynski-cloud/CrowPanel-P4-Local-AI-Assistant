#include "app.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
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
static lv_obj_t *screen,*home,*setup,*keyboard,*fields,*status,*result,*ring,*core,*context,*chatbox,*visualbox,*musicbox,*musiclist,*context_title,*clock_label,*timer_label,*wake_label,*music_title,*music_status,*music_toggle_label,*list_info,*yesbtn,*nobtn,*talkbtn,*visionbtn,*music_toggle,*connect_button,*volume_slider,*brightness_slider,*speak_switch,*lang_switch,*wake_switch,*form_info,*ap_status_label,*canvas,*diagnostic_canvas,*bigclock,*bars[10];
static lv_obj_t *music_shuffle_label,*volume_value_label,*sd_status_label,*editing_field;
static lv_obj_t *seek_back_button,*seek_forward_button,*eq_overlay,*eq_sliders[3],*eq_values[3],*eq_info;
static lv_obj_t *resume_yes,*resume_no,*healthbtn;
static int eq_original[3];
static lv_obj_t *diagnostic,*diagnostic_text,*diagnostic_content,*diagnostic_save,*diagnostic_retake,*diagnostic_capture,*diagnostic_gallery,*diagnostic_back;
static lv_obj_t *photo_save,*photo_retake,*clear_button,*picture_action;
static bool diagnostic_open,diagnostic_visual,diagnostic_visual_ready;
static uint8_t *image_rgb;
static uint32_t image_stride;
static visual_t latest_visual;
static void diagnostic_render(const visual_t *v);
static lv_obj_t *voice_pitch_slider,*voice_warmth_slider,*voice_pitch_label,*voice_warmth_label;
static lv_obj_t *camera_brightness_slider,*camera_contrast_slider,*camera_saturation_slider,*camera_hflip_switch,*camera_vflip_switch;
static lv_obj_t *network_source_switch,*shuffle_switch,*nas_host_input,*nas_share_input,*nas_user_input,*nas_password_input,*nas_folders_input;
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
    const char *title=photo_confirmation_pending()&&!music_open&&last_kind==VIEW_PICTURE?"KEEP THIS PHOTO?":music_open?"MUSIC LIBRARY":last_kind==VIEW_CHAT?"CONVERSATION":last_kind==VIEW_CLOCK?"LOCAL TIME":last_kind==VIEW_WEATHER?"WEATHER / 24H":last_kind==VIEW_PICTURE||last_kind==VIEW_GALLERY?"PICTURES":"LIVE DASHBOARD";
    update_label(context_title,title);
    update_label(music_toggle_label,music_open?"Close":"Library");
    hidden(location_button,music_open||last_kind!=VIEW_WEATHER);
    bool review=photo_confirmation_pending()&&!music_open&&last_kind==VIEW_PICTURE;
    hidden(photo_save,!review);hidden(photo_retake,!review);hidden(clear_button,review);
    hidden(picture_action,music_open||review||(last_kind!=VIEW_PICTURE&&last_kind!=VIEW_GALLERY));
    if(picture_action){
        const char *action=!strcmp(latest_visual.title,"Live camera")?"Stop camera":
                           last_kind==VIEW_PICTURE&&!strcmp(latest_visual.title,"Camera preview")?"Take photo":"Gallery";
        update_label(lv_obj_get_child(picture_action,0),action);
    }

}
static void show_chat(void){music_open=false;display_context();}
static void on_job(lv_event_t*e){
    job_kind_t j=(job_kind_t)(intptr_t)lv_event_get_user_data(e);
    if(board_voice_active()&&(j==JOB_VOICE||j==JOB_YES||j==JOB_NO||j==JOB_CLEAR))board_voice_stop();
    if(!submit(j,NULL))return;
    if(!photo_confirmation_pending()&&(j==JOB_VOICE||j==JOB_VISION||j==JOB_WEATHER||j==JOB_CLOCK||j==JOB_DASHBOARD||j==JOB_YES||j==JOB_NO||j==JOB_CLEAR))show_chat();
}
static void on_picture_action(lv_event_t *e){
    (void)e;
    job_kind_t job=!strcmp(latest_visual.title,"Live camera")?JOB_CAMERA_STOP:
                   last_kind==VIEW_PICTURE&&!strcmp(latest_visual.title,"Camera preview")?JOB_CAPTURE_PHOTO:JOB_SD_PICTURES;
    submit(job,NULL);
}
static void on_music(lv_event_t*e){
    (void)e;music_open=!music_open;display_context();
    if(music_open){media_view_t m;media_read(&m);if(!m.count){settings_t cfg;settings_get(&cfg);submit(cfg.music_network_default?JOB_LIBRARY:JOB_SD,cfg.music_network_default?"tracks:0":NULL);}}
}
static void on_library(lv_event_t*e){
    intptr_t k=(intptr_t)lv_event_get_user_data(e);music_open=true;display_context();
    if(k==LIB_SD)submit(JOB_SD,NULL);
    else if(k==LIB_NAS_FOLDERS)submit(JOB_NAS_DISCOVER,NULL);
    else submit(JOB_LIBRARY,k==LIB_PLAYLISTS?"playlists:0":"tracks:0");
}
static void on_page(lv_event_t*e){
    media_view_t m;media_read(&m);if(m.kind==LIB_SD)return;int delta=(int)(intptr_t)lv_event_get_user_data(e);int page_offset=(int)m.offset+delta*MEDIA_MAX;
    if(page_offset<0||(unsigned)page_offset>=m.total)return;
    char p[32];
    const char *name=m.kind==LIB_PLAYLISTS?"playlists":m.kind==LIB_NAS_FOLDERS?"folders":"tracks";
    snprintf(p,sizeof p,"%s:%d",name,page_offset);
    submit(JOB_LIBRARY,p);
}
static void on_track(lv_event_t*e){char b[12];snprintf(b,sizeof b,"%u",(unsigned)(uintptr_t)lv_event_get_user_data(e));submit(JOB_SELECT,b);}
static void on_play(lv_event_t*e){(void)e;submit(media_active()?JOB_PAUSE:JOB_RESUME,NULL);}
static void on_volume_adjust(lv_event_t*e){
    int delta=(int)(intptr_t)lv_event_get_user_data(e);settings_t cfg;settings_get(&cfg);cfg.volume+=delta;if(cfg.volume<0)cfg.volume=0;if(cfg.volume>100)cfg.volume=100;
    if(settings_save(&cfg)){board_volume(cfg.volume);char text[48];snprintf(text,sizeof text,"Volume %d%%",cfg.volume);update_label(volume_value_label,text);}
}
static void on_shuffle_toggle(lv_event_t*e){(void)e;submit(JOB_SHUFFLE,media_shuffle_enabled()?"0":"1");}
static void eq_slider_changed(lv_event_t *e)
{
    (void)e;
    int v[3];for(unsigned i=0;i<3;i++){v[i]=(int)lv_slider_get_value(eq_sliders[i]);lv_label_set_text_fmt(eq_values[i],"%+d dB",v[i]);}
    music_eq_set(v[0],v[1],v[2]);
    update_label(eq_info,"Live preview | Save to remember these settings");
}
static void eq_preset(lv_event_t *e)
{
    static const int presets[3][3]={{0,0,0},{3,0,-3},{-2,2,3}};
    unsigned n=(unsigned)(uintptr_t)lv_event_get_user_data(e);if(n>=3)return;
    for(unsigned i=0;i<3;i++)lv_slider_set_value(eq_sliders[i],presets[n][i],LV_ANIM_OFF);
    eq_slider_changed(NULL);
}
static void eq_close(lv_event_t *e)
{
    bool save=(uintptr_t)lv_event_get_user_data(e)!=0;
    if(save&&!music_eq_save()){update_label(eq_info,"Could not save. Try again or cancel.");return;}
    if(!save)music_eq_set(eq_original[0],eq_original[1],eq_original[2]);
    lv_obj_delete(eq_overlay);eq_overlay=NULL;
}
static void show_music_eq(lv_event_t *e)
{
    (void)e;if(eq_overlay)return;
    music_eq_get(&eq_original[0],&eq_original[1],&eq_original[2]);
    eq_overlay=panel_at(screen,0,0,1024,600,bg,0);lv_obj_set_style_bg_opa(eq_overlay,LV_OPA_80,0);lv_obj_add_flag(eq_overlay,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *p=panel_at(eq_overlay,202,61,620,478,panel,22);outline(p,edge,2);
    label(p,"MUSIC SOUND",26,20,&lv_font_montserrat_28,ink);
    label(p,"Three-band tone control | Music only",26,62,&lv_font_montserrat_14,muted);
    static const char *names[]={"Bass","Mid","Treble"};
    for(unsigned i=0;i<3;i++){
        int y=104+(int)i*76;label(p,names[i],26,y,&lv_font_montserrat_20,ink);
        eq_values[i]=label(p,"0 dB",480,y,&lv_font_montserrat_20,accent);
        eq_sliders[i]=lv_slider_create(p);lv_obj_set_pos(eq_sliders[i],38,y+34);lv_obj_set_size(eq_sliders[i],540,12);lv_slider_set_range(eq_sliders[i],-6,6);
        lv_slider_set_value(eq_sliders[i],eq_original[i],LV_ANIM_OFF);
    }
    button(p,"Flat",26,333,178,42,eq_preset,(void*)0);button(p,"Warm",221,333,178,42,eq_preset,(void*)1);button(p,"Clear",416,333,178,42,eq_preset,(void*)2);
    eq_info=label(p,"Live preview",26,386,&lv_font_montserrat_14,muted);label_limit(eq_info,568);
    button(p,"Cancel",26,416,276,44,eq_close,(void*)0);button(p,"Save & close",318,416,276,44,eq_close,(void*)1);
    for(unsigned i=0;i<3;i++)lv_obj_add_event_cb(eq_sliders[i],eq_slider_changed,LV_EVENT_VALUE_CHANGED,NULL);
    eq_slider_changed(NULL);
}
static void hide_keyboard(void){
    if(!keyboard||!fields)return;
    lv_keyboard_set_textarea(keyboard,NULL);
    if(editing_field){
        lv_obj_send_event(editing_field,LV_EVENT_DEFOCUSED,NULL);
        lv_obj_remove_state(editing_field,LV_STATE_FOCUSED);
        outline(editing_field,raised,1);
        lv_obj_set_style_bg_opa(editing_field,LV_OPA_TRANSP,LV_PART_CURSOR);
        lv_obj_set_style_border_width(editing_field,0,LV_PART_CURSOR);
        editing_field=NULL;
    }
    hidden(keyboard,true);lv_obj_set_height(fields,414);
}
static void focus(lv_event_t*e){
    if(!setup_open||diagnostic_open)return;
    lv_obj_t*ta=lv_event_get_target(e);
    if(editing_field!=ta){
        hide_keyboard();editing_field=ta;
        lv_obj_add_state(ta,LV_STATE_FOCUSED);
        lv_obj_set_style_bg_color(ta,col(accent),LV_PART_CURSOR);
        lv_obj_set_style_bg_opa(ta,LV_OPA_TRANSP,LV_PART_CURSOR);
        lv_obj_set_style_border_color(ta,col(accent),LV_PART_CURSOR);
        lv_obj_set_style_border_side(ta,LV_BORDER_SIDE_LEFT,LV_PART_CURSOR);
        lv_obj_set_style_border_opa(ta,LV_OPA_COVER,LV_PART_CURSOR);
        lv_obj_set_style_border_width(ta,2,LV_PART_CURSOR);
        lv_obj_set_style_anim_duration(ta,450,LV_PART_CURSOR);
        lv_obj_set_style_pad_left(ta,1,LV_PART_CURSOR);
        lv_obj_set_style_pad_right(ta,1,LV_PART_CURSOR);
        outline(ta,accent,2);
        lv_obj_send_event(ta,LV_EVENT_FOCUSED,NULL);
    }
    lv_keyboard_set_textarea(keyboard,ta);hidden(keyboard,false);lv_obj_set_height(fields,185);lv_obj_scroll_to_view(ta,LV_ANIM_OFF);
}
static void key_event(lv_event_t*e){lv_event_code_t c=lv_event_get_code(e);if(c==LV_EVENT_READY||c==LV_EVENT_CANCEL)hide_keyboard();}
static bool is_busy(void){char state[64];static char answer[ANSWER_MAX];bool b;state_read(state,answer,&b);return b;}
static void show_home(lv_event_t*e){
    (void)e;hide_keyboard();
    if(board_camera_stream_active())submit(JOB_CAMERA_STOP,NULL);
    setup_open=false;location_edit=false;display_test_open=false;diagnostic_open=false;diagnostic_visual=false;diagnostic_visual_ready=false;diagnostic_canvas=NULL;
    hidden(diagnostic,true);if(display_test)hidden(display_test,true);hidden(setup,true);hidden(home,false);wake_suspend(false);
}
static void diagnostic_close(lv_event_t *e){
    (void)e;
    if(photo_confirmation_pending()&&!submit(JOB_CLEAR,NULL))return;
    if(board_camera_stream_active()&&!submit(JOB_CAMERA_STOP,NULL))return;
    diagnostic_open=false;diagnostic_visual=false;diagnostic_visual_ready=false;diagnostic_canvas=NULL;hidden(diagnostic,true);
}
static void diagnostic_action(lv_event_t *e){
    job_kind_t j=(job_kind_t)(intptr_t)lv_event_get_user_data(e);
    if(submit(j,NULL)){if(j==JOB_CAPTURE_PHOTO||j==JOB_SD_PICTURES||j==JOB_NO){diagnostic_visual_ready=false;lv_obj_clean(diagnostic_content);}update_label(diagnostic_text,"Working...");}
}
static void voice_slider_changed(lv_event_t *e)
{
    (void)e;
    if(voice_pitch_label&&voice_pitch_slider)lv_label_set_text_fmt(voice_pitch_label,"Pitch / speed: %d%%",(int)lv_slider_get_value(voice_pitch_slider));
    if(voice_warmth_label&&voice_warmth_slider)lv_label_set_text_fmt(voice_warmth_label,"Warmth: %d%%",(int)lv_slider_get_value(voice_warmth_slider));
}
static bool apply_voice_profile(void)
{
    return voice_pitch_slider&&voice_warmth_slider&&voice_profile_save(lv_slider_get_value(voice_pitch_slider),lv_slider_get_value(voice_warmth_slider));
}
static bool apply_voice_configuration(void)
{
    if(!inputs[2]||!inputs[3]||!inputs[4]||!inputs[8]||!inputs[9])return false;
    settings_t c;settings_get(&c);
    const char *host=lv_textarea_get_text(inputs[2]);
    const char *port=lv_textarea_get_text(inputs[3]);
    const char *token=lv_textarea_get_text(inputs[4]);
    const char *tts=lv_textarea_get_text(inputs[8]);
    const char *voice=lv_textarea_get_text(inputs[9]);
    if(!tts[0]||strlen(host)>=sizeof c.host||strlen(port)>=sizeof c.port||
       strlen(token)>=sizeof c.token||strlen(tts)>=sizeof c.tts||strlen(voice)>=sizeof c.voice)return false;
    memcpy(c.host,host,strlen(host)+1);memcpy(c.port,port,strlen(port)+1);
    memcpy(c.token,token,strlen(token)+1);memcpy(c.tts,tts,strlen(tts)+1);memcpy(c.voice,voice,strlen(voice)+1);
    c.polish=lv_obj_has_state(lang_switch,LV_STATE_CHECKED);
    c.volume=lv_slider_get_value(volume_slider);
    if(!settings_save(&c)||!apply_voice_profile())return false;
    board_volume(c.volume);
    return true;
}
static void jump_voice_sound(lv_event_t *e)
{
    (void)e;hide_keyboard();if(voice_pitch_label)lv_obj_scroll_to_view(voice_pitch_label,LV_ANIM_ON);
}
static bool start_settings_job(job_kind_t job)
{
    hide_keyboard();
    if(job==JOB_TEST_VOICE&&!apply_voice_configuration()){update_label(form_info,"Check LocalAI host, port, TTS model, voice ID and voice controls.");return false;}
    if(!submit(job,NULL)){update_label(form_info,"Hector is busy. Please try the test again.");return false;}
    diagnostic_open=true;diagnostic_visual_ready=false;diagnostic_canvas=NULL;
    diagnostic_visual=job==JOB_TEST_CAMERA||job==JOB_CAPTURE_PHOTO||job==JOB_SD_PICTURES||job==JOB_SD_STATUS;
    lv_obj_clean(diagnostic_content);
    hidden(diagnostic_save,true);hidden(diagnostic_retake,true);hidden(diagnostic_capture,true);hidden(diagnostic_gallery,true);
    update_label(diagnostic_text,"Working...");hidden(diagnostic,false);lv_obj_move_foreground(diagnostic);
    return true;
}
static void apply_voice_sound(lv_event_t *e)
{
    (void)e;
    update_label(form_info,"Saving the selected voice and playing a preview now.");
    start_settings_job(JOB_TEST_VOICE);
}
static void settings_job(lv_event_t *e){start_settings_job((job_kind_t)(intptr_t)lv_event_get_user_data(e));}
static void switch_set(lv_obj_t*o,bool value){if(value)lv_obj_add_state(o,LV_STATE_CHECKED);else lv_obj_remove_state(o,LV_STATE_CHECKED);}
static void show_settings(lv_event_t*e)
{
    (void)e;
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
    lv_slider_set_value(voice_pitch_slider,voice_pitch_get(),LV_ANIM_OFF);
    lv_slider_set_value(voice_warmth_slider,voice_warmth_get(),LV_ANIM_OFF);voice_slider_changed(NULL);
    switch_set(speak_switch,cfg.speak);
    switch_set(lang_switch,cfg.polish);
    switch_set(wake_switch,cfg.wake_enabled);
    lv_slider_set_value(camera_brightness_slider,cfg.camera_brightness,LV_ANIM_OFF);
    lv_slider_set_value(camera_contrast_slider,cfg.camera_contrast,LV_ANIM_OFF);
    lv_slider_set_value(camera_saturation_slider,cfg.camera_saturation,LV_ANIM_OFF);
    switch_set(camera_hflip_switch,cfg.camera_hflip);
    switch_set(camera_vflip_switch,cfg.camera_vflip);
    switch_set(network_source_switch,cfg.music_network_default);
    switch_set(shuffle_switch,cfg.music_shuffle);
    lv_textarea_set_text(nas_host_input,cfg.nas_host);
    lv_textarea_set_text(nas_share_input,cfg.nas_share);
    lv_textarea_set_text(nas_user_input,cfg.nas_user);
    lv_textarea_set_text(nas_password_input,cfg.nas_password);
    lv_textarea_set_text(nas_folders_input,cfg.nas_folders);
    lv_label_set_text(form_info,"Weather needs only Wi-Fi and a location. Hardware, microSD and QNAP settings are below.");
    storage_status_t sd={0};storage_status(&sd);
    if(sd_status_label){
        char sd_text[180];
        if(sd.mounted && !sd.total_bytes){
            snprintf(sd_text,sizeof sd_text,"Card ready: capacity unavailable | %u MP3/WAV | %u JPEG",sd.music_count,sd.picture_count);
        }else if(sd.mounted){
            unsigned long long free_mb=(unsigned long long)(sd.free_bytes/(1024ULL*1024ULL));
            unsigned long long total_mb=(unsigned long long)(sd.total_bytes/(1024ULL*1024ULL));
            snprintf(sd_text,sizeof sd_text,"Card ready: %llu MB free of %llu MB | %u MP3/WAV | %u JPEG",free_mb,total_mb,sd.music_count,sd.picture_count);
        }else snprintf(sd_text,sizeof sd_text,"No card detected. Use FAT32 with /music, /pictures and /photos folders.");
        lv_label_set_text(sd_status_label,sd_text);
    }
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
static void show_location(lv_event_t*e){(void)e;show_settings(NULL);if(setup_open){location_edit=true;lv_obj_scroll_to_view(weather_city_input,LV_ANIM_OFF);}}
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
        const size_t len = strlen(t);
        if(len>=sizes[i]){
            lv_label_set_text(form_info,"Field is too long in UTF-8 bytes.");
            return;
        }
        memcpy(dest[i],t,len+1);
    }
    lv_obj_t *nas_inputs[]={nas_host_input,nas_share_input,nas_user_input,nas_password_input,nas_folders_input};
    char *nas_dest[]={c.nas_host,c.nas_share,c.nas_user,c.nas_password,c.nas_folders};
    size_t nas_sizes[]={sizeof c.nas_host,sizeof c.nas_share,sizeof c.nas_user,sizeof c.nas_password,sizeof c.nas_folders};
    for(int i=0;i<5;i++){
        const char *text=lv_textarea_get_text(nas_inputs[i]);
        const size_t len=strlen(text);
        if(len>=nas_sizes[i]){lv_label_set_text(form_info,"A QNAP field is too long.");return;}
        memcpy(nas_dest[i],text,len+1);
    }
    c.volume=lv_slider_get_value(volume_slider);
    c.brightness=lv_slider_get_value(brightness_slider);
    c.camera_brightness=lv_slider_get_value(camera_brightness_slider);
    c.camera_contrast=lv_slider_get_value(camera_contrast_slider);
    c.camera_saturation=lv_slider_get_value(camera_saturation_slider);
    c.speak=lv_obj_has_state(speak_switch,LV_STATE_CHECKED);
    c.polish=lv_obj_has_state(lang_switch,LV_STATE_CHECKED);
    c.wake_enabled=lv_obj_has_state(wake_switch,LV_STATE_CHECKED);
    c.camera_hflip=lv_obj_has_state(camera_hflip_switch,LV_STATE_CHECKED);
    c.camera_vflip=lv_obj_has_state(camera_vflip_switch,LV_STATE_CHECKED);
    c.music_network_default=lv_obj_has_state(network_source_switch,LV_STATE_CHECKED);
    c.music_shuffle=lv_obj_has_state(shuffle_switch,LV_STATE_CHECKED);
    if(!settings_save(&c)){
        lv_label_set_text(form_info,"Check Wi-Fi, private addresses, weather city, country code, time zone and models.");
        return;
    }
    if(!apply_voice_profile()){lv_label_set_text(form_info,"Could not save voice sound.");return;}
    board_brightness(c.brightness);board_volume(c.volume);
    board_camera_configure(c.camera_brightness,c.camera_contrast,c.camera_saturation,c.camera_hflip,c.camera_vflip);
    media_set_shuffle(c.music_shuffle);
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
static void discover_qnap(lv_event_t *e)
{
    (void)e;if(is_busy())return;hide_keyboard();settings_t cfg;settings_get(&cfg);
    const char *companion=lv_textarea_get_text(inputs[11]);const char *token=lv_textarea_get_text(inputs[12]);
    const char *host=lv_textarea_get_text(nas_host_input),*share=lv_textarea_get_text(nas_share_input),*user=lv_textarea_get_text(nas_user_input),*password=lv_textarea_get_text(nas_password_input),*folders=lv_textarea_get_text(nas_folders_input);
    if(strlen(companion)>=sizeof cfg.companion_host||strlen(token)>=sizeof cfg.companion_token||strlen(host)>=sizeof cfg.nas_host||strlen(share)>=sizeof cfg.nas_share||strlen(user)>=sizeof cfg.nas_user||strlen(password)>=sizeof cfg.nas_password||strlen(folders)>=sizeof cfg.nas_folders){lv_label_set_text(form_info,"A QNAP or companion field is too long.");return;}
    memcpy(cfg.companion_host,companion,strlen(companion)+1);
    memcpy(cfg.companion_token,token,strlen(token)+1);
    memcpy(cfg.nas_host,host,strlen(host)+1);
    memcpy(cfg.nas_share,share,strlen(share)+1);
    memcpy(cfg.nas_user,user,strlen(user)+1);
    memcpy(cfg.nas_password,password,strlen(password)+1);
    memcpy(cfg.nas_folders,folders,strlen(folders)+1);
    cfg.music_network_default=lv_obj_has_state(network_source_switch,LV_STATE_CHECKED);cfg.music_shuffle=lv_obj_has_state(shuffle_switch,LV_STATE_CHECKED);
    if(!settings_save(&cfg)){lv_label_set_text(form_info,"Check companion token, private QNAP IP and share name.");return;}
    media_set_shuffle(cfg.music_shuffle);show_home(NULL);music_open=true;display_context();submit(JOB_NAS_DISCOVER,NULL);
}
static lv_obj_t *field(lv_obj_t*p,const char*name,int x,int y,int max,bool secret){label(p,name,x,y,&lv_font_montserrat_14,muted);lv_obj_t*t=lv_textarea_create(p);lv_obj_set_pos(t,x,y+21);lv_obj_set_size(t,445,43);lv_textarea_set_one_line(t,true);lv_textarea_set_max_length(t,max);lv_textarea_set_password_mode(t,secret);lv_obj_set_style_text_font(t,&lv_font_montserrat_20,0);lv_obj_set_style_text_color(t,col(ink),0);lv_obj_set_style_bg_color(t,col(bg),0);lv_obj_set_style_border_color(t,col(raised),0);lv_obj_set_style_border_width(t,1,0);lv_obj_set_style_bg_opa(t,LV_OPA_TRANSP,LV_PART_CURSOR);lv_obj_set_style_border_width(t,0,LV_PART_CURSOR);lv_obj_remove_flag(t,LV_OBJ_FLAG_CLICK_FOCUSABLE);lv_obj_set_scroll_dir(t,LV_DIR_HOR);lv_obj_add_flag(t,LV_OBJ_FLAG_SCROLL_CHAIN_VER);lv_obj_add_event_cb(t,focus,LV_EVENT_SHORT_CLICKED,NULL);return t;}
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
// Weather fields are validated by the parser, but never pass an unbounded
// floating-point value to a small printf buffer. Keep the same units/rounding.
static bool weather_round(float value, float min, float max, int scale, int *out)
{
    if (!isfinite(value) || value < min || value > max) return false;
    *out = (int)lroundf(value * (float)scale);
    return true;
}
static void weather_view(const weather_t*w){
 char b[120],part[64];int val;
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
 if(weather_round(w->temperature,-100.0f,100.0f,10,&val)){
  const unsigned mag=(unsigned)(val<0?-val:val);
  snprintf(b,sizeof b,"%s%u.%u C",val<0?"-":"",mag/10U,mag%10U);
 }else snprintf(b,sizeof b,"-- C");
 label(hero,b,145,31,&lv_font_montserrat_36,ink);
 label_limit(label(hero,weather_condition(w->icon),146,79,&lv_font_montserrat_14,accent),205);
 b[0]=0;
 if(w->pressure_valid&&weather_round(w->pressure,800.0f,1200.0f,1,&val)){snprintf(part,sizeof part,"%d hPa  ",val);strncat(b,part,sizeof b-strlen(b)-1);}
 if(w->aqi_valid){snprintf(part,sizeof part,"AQI %d",w->aqi);strncat(b,part,sizeof b-strlen(b)-1);}
 if(w->humidity_valid&&weather_round(w->humidity,0.0f,100.0f,1,&val)){snprintf(part,sizeof part,"%d%% RH",val);strncat(b,part,sizeof b-strlen(b)-1);}
 label_limit(label(hero,b,370,38,&lv_font_montserrat_14,muted),208);
 if(w->wind_valid&&weather_round(w->wind,0.0f,500.0f,1,&val)){snprintf(b,sizeof b,"Wind %d km/h",val);label_limit(label(hero,b,370,60,&lv_font_montserrat_14,muted),208);}
 if(w->feels_valid&&weather_round(w->feels,-100.0f,100.0f,1,&val)){snprintf(b,sizeof b,"Feels %d C",val);label_limit(label(hero,b,370,w->wind_valid?81:60,&lv_font_montserrat_14,muted),208);}
 label_limit(label(visualbox,"NEXT 24 HOURS / 3H INTERVALS",2,143,&lv_font_montserrat_14,muted),360);label_limit(label(visualbox,w->stamp,372,143,&lv_font_montserrat_14,muted),212);
 for(unsigned i=0;i<WEATHER_POINTS;i++){
  const weather_point_t*f=&w->points[i];lv_obj_t*tile=panel_at(visualbox,i*74,166,68,124,raised,10);
  if (f->valid) { snprintf(b, sizeof b, "%02u:00", f->hour); }
  else { snprintf(b, sizeof b, "--:--"); }
  lv_obj_t*l=label(tile,b,0,9,&lv_font_montserrat_14,muted);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if (f->valid&&weather_round(f->temperature,-100.0f,100.0f,1,&val)) { snprintf(b, sizeof b, "%d C", val); }
  else { snprintf(b, sizeof b, "--"); }
  l=label(tile,b,0,35,&lv_font_montserrat_20,ink);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if (f->rain_valid) { snprintf(b, sizeof b, "P %u%%", f->rain); }
  else { snprintf(b, sizeof b, "P --"); }
  l=label(tile,b,0,73,&lv_font_montserrat_14,0x65bdf5);lv_obj_set_width(l,68);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
  if(f->rain_valid){lv_obj_t*bar=lv_bar_create(tile);lv_obj_set_pos(bar,8,101);lv_obj_set_size(bar,52,5);lv_bar_set_range(bar,0,100);lv_bar_set_value(bar,f->rain,LV_ANIM_OFF);lv_obj_set_style_bg_color(bar,col(0x304960),0);lv_obj_set_style_bg_color(bar,col(0x65bdf5),LV_PART_INDICATOR);}
 }
}
static bool prepare_picture(void)
{
    if(!image_buffer)return false;
    if(!image_rgb){
        image_stride=lv_draw_buf_width_to_stride(PIC_W,LV_COLOR_FORMAT_RGB888);
        image_rgb=heap_caps_aligned_alloc(64,(size_t)image_stride*PIC_H,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    }
    if(!image_rgb)return false;
    // LVGL RGB888 stores B, G, R in increasing addresses. The service
    // returns native RGB565; explicitly convert instead of mixing formats.
    for(unsigned y=0;y<PIC_H;y++){
        uint8_t *dst=image_rgb+(size_t)y*image_stride;
        if(image_stride>PIC_W*3U)memset(dst+PIC_W*3U,0,image_stride-PIC_W*3U);
        for(unsigned x=0;x<PIC_W;x++){
            size_t i=((size_t)y*PIC_W+x)*2U;
            unsigned px=image_buffer[i]|((unsigned)image_buffer[i+1]<<8);
            unsigned r=(px>>11)&31U,g=(px>>5)&63U,b=px&31U;
            dst[x*3]= (uint8_t)((b<<3)|(b>>2));
            dst[x*3+1]=(uint8_t)((g<<2)|(g>>4));
            dst[x*3+2]=(uint8_t)((r<<3)|(r>>2));
        }
    }
    return true;
}
static lv_obj_t *picture_canvas(lv_obj_t *parent){
    lv_obj_t *c=lv_canvas_create(parent);lv_canvas_set_buffer(c,image_rgb,PIC_W,PIC_H,LV_COLOR_FORMAT_RGB888);lv_obj_set_pos(c,0,0);return c;
}
static void on_picture(lv_event_t *e){char b[12];snprintf(b,sizeof b,"%u",(unsigned)(uintptr_t)lv_event_get_user_data(e));submit(JOB_SD_PICTURE_SELECT,b);}
static void on_gallery_page(lv_event_t *e){submit(JOB_SD_PICTURE_PAGE,(intptr_t)lv_event_get_user_data(e)<0?"-1":"1");}
static void gallery_rows(lv_obj_t *parent,const visual_t *v){
    label_limit(label(parent,v->title,2,8,&lv_font_montserrat_14,muted),386);
    lv_obj_t *prev=button(parent,"<",430,0,72,32,on_gallery_page,(void*)(intptr_t)-1);
    lv_obj_t *next=button(parent,">",510,0,72,32,on_gallery_page,(void*)(intptr_t)1);
    disabled(prev,!strncmp(v->title,"Pictures 1-",11));disabled(next,strstr(v->title," | more")==NULL);
    for(unsigned i=0;i<v->count&&i<6;i++){
        lv_obj_t *b=button(parent,"",0,36+i*42,588,39,on_picture,(void*)(uintptr_t)i);
        lv_obj_t *l=lv_obj_get_child(b,0);lv_label_set_text(l,v->cards[i].value);label_limit(l,486);lv_obj_align(l,LV_ALIGN_LEFT_MID,92,0);
        label(b,v->cards[i].label,12,12,&lv_font_montserrat_14,accent);
    }
}
static void diagnostic_render(const visual_t *v){
    diagnostic_visual_ready=v->kind==VIEW_PICTURE||v->kind==VIEW_GALLERY||v->kind==VIEW_CARDS;
    diagnostic_canvas=NULL;
    lv_obj_clean(diagnostic_content);
    if(v->kind==VIEW_PICTURE&&image_rgb)diagnostic_canvas=picture_canvas(diagnostic_content);
    else if(v->kind==VIEW_GALLERY)gallery_rows(diagnostic_content,v);
    else if(v->kind==VIEW_CARDS){for(unsigned i=0;i<v->count&&i<6;i++){
        label_limit(label(diagnostic_content,v->cards[i].label,6,i*44,&lv_font_montserrat_14,muted),180);
        label_limit(label(diagnostic_content,v->cards[i].value,192,i*44,&lv_font_montserrat_20,ink),390);
    }}
}
static void render_visual(const visual_t*v){bool preserve_music=music_open&&last_kind==VIEW_WEATHER&&v->kind==VIEW_WEATHER;latest_visual=*v;weather_art=NULL;lv_obj_clean(visualbox);bigclock=NULL;canvas=NULL;last_kind=v->kind;if(v->kind==VIEW_CARDS){label_limit(label(visualbox,v->title,2,0,&lv_font_montserrat_14,muted),580);for(unsigned i=0;i<v->count&&i<6;i++){lv_obj_t*p=panel_at(visualbox,(i%2)*298,26+(i/2)*85,286,76,raised,12);label_limit(label(p,v->cards[i].label,12,8,&lv_font_montserrat_14,muted),262);label_limit(label(p,v->cards[i].value,12,29,&lv_font_montserrat_20,ink),262);if(v->cards[i].percent>=0){lv_obj_t*b=lv_bar_create(p);lv_obj_set_pos(b,12,61);lv_obj_set_size(b,262,5);lv_bar_set_range(b,0,100);lv_bar_set_value(b,v->cards[i].percent,LV_ANIM_OFF);lv_obj_set_style_bg_color(b,col(accent),LV_PART_INDICATOR);}}}else if(v->kind==VIEW_WEATHER){weather_view(&v->weather);}else if(v->kind==VIEW_CLOCK){bigclock=label(visualbox,"--:--",0,80,&lv_font_montserrat_48,accent);lv_obj_set_width(bigclock,588);lv_obj_set_style_text_align(bigclock,LV_TEXT_ALIGN_CENTER,0);lv_obj_t*d=label(visualbox,"LOCAL TIME",0,145,&lv_font_montserrat_20,muted);lv_obj_set_width(d,588);lv_obj_set_style_text_align(d,LV_TEXT_ALIGN_CENTER,0);}else if(v->kind==VIEW_PICTURE){if(prepare_picture())canvas=picture_canvas(visualbox);else label(visualbox,"Picture memory unavailable.",8,8,&lv_font_montserrat_20,amber);}else if(v->kind==VIEW_GALLERY){gallery_rows(visualbox,v);}if(!preserve_music)music_open=false;display_context();if(diagnostic_open&&diagnostic_visual)diagnostic_render(v);}
static void render_library(const media_view_t*m)
{
    int32_t old_scroll=lv_obj_get_scroll_y(musiclist);lv_obj_clean(musiclist);char info[128];
    const char *source=m->kind==LIB_SD?(m->sd_ready?"microSD MP3/WAV":"No microSD"):m->kind==LIB_PLAYLISTS?"QNAP playlists":m->kind==LIB_NAS_FOLDERS?"QNAP folders":"Network music";
    snprintf(info,sizeof info,"%s  |  %u-%u of %u",source,m->count?m->offset+1:0,m->offset+m->count,m->total);lv_label_set_text(list_info,info);
    if(!m->count){label(musiclist,m->kind==LIB_NAS_FOLDERS?"No folders. Check QNAP address, share, login and companion.":"No items. Choose a source or check Settings.",8,8,&lv_font_montserrat_14,muted);return;}
    for(unsigned i=0;i<m->count;i++){
        lv_obj_t*b=button(musiclist,"",0,i*47,568,43,on_track,(void*)(uintptr_t)i);
        if(m->kind==LIB_NAS_FOLDERS&&!strncmp(m->items[i],"[x]",3))lv_obj_set_style_bg_color(b,col(0x17606b),0);
        lv_obj_t*l=lv_obj_get_child(b,0);lv_obj_set_width(l,536);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);lv_obj_align(l,LV_ALIGN_LEFT_MID,14,0);lv_label_set_text(l,m->items[i]);
        if((int)i==m->playing_index){lv_obj_set_style_bg_color(b,col(0x17606b),0);outline(b,accent,2);lv_obj_set_style_text_color(l,col(accent),0);lv_obj_set_style_text_font(l,&lv_font_montserrat_28,0);}
    }
    lv_obj_scroll_to_y(musiclist,old_scroll,LV_ANIM_OFF);
}
static void timer_cb(lv_timer_t*t)
{
    (void)t;char state[64];static char answer[ANSWER_MAX];bool is_busy_now;state_read(state,answer,&is_busy_now);
    if(strcmp(state,prev_status)){
        lv_label_set_text(status,state);strcpy(prev_status,state);
        uint32_t color=!strcmp(state,"ERROR")||!strcmp(state,"OFFLINE")||!strcmp(state,"TOUCH OFFLINE")||!strcmp(state,"VOICE OFFLINE")?amber:!strcmp(state,"LISTENING")||!strcmp(state,"CAMERA ACTIVE")?0x60efb7:!strcmp(state,"THINKING")||!strcmp(state,"TRANSCRIBING")?blue:accent;
        lv_obj_set_style_text_color(status,col(color),0);lv_obj_set_style_bg_color(ring,col(color),0);for(int i=0;i<3;i++)lv_obj_set_style_bg_color(orbit_dots[i],col(i==2?blue:color),0);
    }
    if(strcmp(answer,prev_answer)){lv_label_set_text(result,answer);strcpy(prev_answer,answer);lv_obj_scroll_to_y(lv_obj_get_parent(result),0,LV_ANIM_OFF);}
    bool pending=confirmation_pending();
    const bool speech_interruptible=board_voice_active();
    hidden(yesbtn,!pending);hidden(nobtn,!pending);
    disabled(yesbtn,is_busy_now&&!speech_interruptible);disabled(nobtn,is_busy_now&&!speech_interruptible);
    disabled(talkbtn,is_busy_now&&!speech_interruptible);disabled(visionbtn,is_busy_now);disabled(connect_button,is_busy_now);

    static media_view_t media;static bool was_active=false;media_read(&media);
    if(media.revision!=previous_media){previous_media=media.revision;render_library(&media);}
    if(media.active&&!was_active&&!pending&&!setup_open){music_open=true;display_context();}
    was_active=media.active;
    const char *track=media.title[0]?media.title:"No track selected";update_label(music_title,track);
    char stat[180];
    if(media.error[0])snprintf(stat,sizeof stat,"%s",media.error);
    else if(media.sd_ready && !media.sd_total_bytes){
        snprintf(stat,sizeof stat,"%s  |  %02u:%02u  |  SD ready%s",media.active?"PLAYING":media.paused?"PAUSED":"STOPPED",media.position/60,media.position%60,media.shuffle?"  |  SHUFFLE":"");
    }else if(media.sd_ready){
        const unsigned long long free_mb=(unsigned long long)(media.sd_free_bytes/(1024ULL*1024ULL));
        snprintf(stat,sizeof stat,"%s  |  %02u:%02u  |  SD %llu MB free%s",media.active?"PLAYING":media.paused?"PAUSED":"STOPPED",media.position/60,media.position%60,free_mb,media.shuffle?"  |  SHUFFLE":"");
    }else snprintf(stat,sizeof stat,"%s  |  %02u:%02u%s",media.active?"PLAYING":media.paused?"PAUSED":"STOPPED",media.position/60,media.position%60,media.shuffle?"  |  SHUFFLE":"");
    update_label(music_status,stat);update_label(lv_obj_get_child(music_toggle,0),media.active?"Pause":"Play");update_label(music_shuffle_label,media.shuffle?"Shuffle on":"Shuffle off");
    disabled(seek_back_button,is_busy_now||!media.title[0]);disabled(seek_forward_button,is_busy_now||!media.title[0]);
    motion_busy=is_busy_now;motion_playing=media.active;motion_level=media.level>100?100:media.level;
    settings_t cfg;settings_get(&cfg);char value[48];snprintf(value,sizeof value,"Vol %d%%",cfg.volume);update_label(volume_value_label,value);
    char wake[100];snprintf(wake,sizeof wake,"%s",media.active?"WAKE OFF DURING MUSIC":setup_open?"MIC DISABLED IN SETTINGS":is_busy_now?"WAKE SUSPENDED":cfg.wake_enabled?"WAKE MODE ENABLED":"PUSH TO TALK");update_label(wake_label,wake);

    static visual_t visual;
    visual_read(&visual,image_buffer,previous_visual);
    if(visual.revision!=previous_visual){
        previous_visual=visual.revision;
        const bool live_frame=visual.kind==VIEW_PICTURE&&!strcmp(visual.title,"Live camera")&&
                              latest_visual.kind==VIEW_PICTURE&&!strcmp(latest_visual.title,"Live camera")&&canvas;
        if(live_frame&&prepare_picture()){
            latest_visual=visual;
            lv_obj_invalidate(canvas);
            if(diagnostic_open&&diagnostic_canvas)lv_obj_invalidate(diagnostic_canvas);
        }else render_visual(&visual);
    }
    const bool keep_visual=resume_confirmation_pending()&&!music_open&&last_kind!=VIEW_CHAT;
    if(pending&&!photo_confirmation_pending()&&!keep_visual){if(music_open){music_open=false;display_context();}if(last_kind!=VIEW_CHAT){last_kind=VIEW_CHAT;display_context();}}
    hidden(resume_yes,!keep_visual);hidden(resume_no,!keep_visual);hidden(visionbtn,keep_visual);hidden(healthbtn,keep_visual);
    disabled(resume_yes,is_busy_now&&!speech_interruptible);disabled(resume_no,is_busy_now&&!speech_interruptible);
    if(keep_visual)update_label(wake_label,"RESUME MUSIC?");
    if(photo_confirmation_pending()&&latest_visual.kind==VIEW_PICTURE&&!music_open){last_kind=VIEW_PICTURE;display_context();}
    if(!pending&&photo_save&&!lv_obj_has_flag(photo_save,LV_OBJ_FLAG_HIDDEN))display_context();
    disabled(photo_save,is_busy_now);disabled(photo_retake,is_busy_now);
    if(diagnostic_open){
        update_label(diagnostic_text,!strcmp(state,"QUEUED")?"Working...":answer[0]?answer:state);
        bool review=diagnostic_visual&&photo_confirmation_pending();
        hidden(diagnostic_save,!review);hidden(diagnostic_retake,!review);
        hidden(diagnostic_capture,!diagnostic_visual_ready||review||latest_visual.kind!=VIEW_PICTURE||
               (strcmp(latest_visual.title,"Camera preview")&&strcmp(latest_visual.title,"Live camera")));
        hidden(diagnostic_gallery,!diagnostic_visual_ready||review||(latest_visual.kind!=VIEW_PICTURE&&latest_visual.kind!=VIEW_GALLERY));
        disabled(diagnostic_save,is_busy_now);disabled(diagnostic_retake,is_busy_now);disabled(diagnostic_capture,is_busy_now);disabled(diagnostic_gallery,is_busy_now);disabled(diagnostic_back,is_busy_now&&review);
    }
    if(setup_open&&sd_status_label){storage_status_t sd;storage_status(&sd);char sd_text[160];
        if(sd.mounted)snprintf(sd_text,sizeof sd_text,"Card ready: %llu MB free of %llu MB | %u MP3/WAV | %u JPEG",(unsigned long long)(sd.free_bytes/1048576ULL),(unsigned long long)(sd.total_bytes/1048576ULL),sd.music_count,sd.picture_count);
        else snprintf(sd_text,sizeof sd_text,"No card detected. Use FAT32; insert with power off.");
        update_label(sd_status_label,sd_text);
    }
    char clock[20],timer[32];clock_text(clock,sizeof clock);timer_text(timer,sizeof timer);update_label(clock_label,clock);update_label(timer_label,timer);if(bigclock)update_label(bigclock,clock);
    if(setup_open&&ap_status_label){char ap[180];setup_ap_describe(ap,sizeof ap);update_label(ap_status_label,ap);}
}
// 20 Hz bounded motion. Only the small orb, weather illustration and music
// bars change. Service polling remains at 150 ms, avoiding large copies at
// animation frequency. Bar heights are amplitude-derived, not FFT bins.
static void motion_cb(lv_timer_t *timer)
{
    (void)timer;
    if(setup_open||display_test_open||eq_overlay)return;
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
 visionbtn=button(left,"Camera",16,332,140,31,on_job,(void*)JOB_TEST_CAMERA);healthbtn=button(left,"Health",164,332,140,31,on_job,(void*)JOB_HEALTH);
 resume_yes=button(left,"Resume",16,332,140,31,on_job,(void*)JOB_YES);resume_no=button(left,"Keep paused",164,332,140,31,on_job,(void*)JOB_NO);hidden(resume_yes,true);hidden(resume_no,true);
 ui_heap_checkpoint("assistant card created");
 context=panel_at(home,362,90,638,366,panel,22);outline(context,edge,1);context_title=label(context,"CONVERSATION",23,16,&lv_font_montserrat_14,accent);panel_at(context,24,42,588,1,edge,0);location_button=button(context,"Location",387,8,126,36,show_location,NULL);hidden(location_button,true);clear_button=button(context,"Clear",523,8,90,36,on_job,(void*)JOB_CLEAR);
 photo_save=button(context,"Save photo",365,8,132,36,on_job,(void*)JOB_YES);photo_retake=button(context,"Retake",503,8,110,36,on_job,(void*)JOB_NO);hidden(photo_save,true);hidden(photo_retake,true);
 picture_action=button(context,"Gallery",365,8,148,36,on_picture_action,NULL);hidden(picture_action,true);
 chatbox=panel_at(context,24,54,590,294,panel,0);lv_obj_t*scroll=panel_at(chatbox,0,0,590,224,panel,0);lv_obj_add_flag(scroll,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(scroll,LV_DIR_VER);result=label(scroll,"Initializing Hector.",0,0,&lv_font_montserrat_28,ink);lv_obj_set_width(result,568);lv_label_set_long_mode(result,LV_LABEL_LONG_WRAP);yesbtn=button(chatbox,"YES",0,237,283,50,on_job,(void*)JOB_YES);lv_obj_set_style_bg_color(yesbtn,col(0x17606b),0);nobtn=button(chatbox,"NO",300,237,283,50,on_job,(void*)JOB_NO);hidden(yesbtn,true);hidden(nobtn,true);
 visualbox=panel_at(context,24,54,588,294,panel,0);hidden(visualbox,true);
 musicbox=panel_at(context,24,54,590,294,panel,0);
 button(musicbox,"Songs",0,0,100,40,on_library,(void*)LIB_TRACKS);button(musicbox,"Playlists",106,0,118,40,on_library,(void*)LIB_PLAYLISTS);button(musicbox,"Folders",230,0,105,40,on_library,(void*)LIB_NAS_FOLDERS);button(musicbox,"microSD",341,0,92,40,on_library,(void*)LIB_SD);button(musicbox,"<",439,0,70,40,on_page,(void*)(intptr_t)-1);button(musicbox,">",515,0,70,40,on_page,(void*)(intptr_t)1);
 list_info=label(musicbox,"Choose a source",3,48,&lv_font_montserrat_14,muted);musiclist=panel_at(musicbox,0,70,588,224,panel,0);lv_obj_add_flag(musiclist,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(musiclist,LV_DIR_VER);hidden(musicbox,true);
 ui_heap_checkpoint("context cards created");
 lv_obj_t*dock=panel_at(home,24,470,976,108,panel,22);lv_obj_set_style_bg_color(dock,col(0x1a3047),0);outline(dock,edge,1);
 lv_obj_t*art=panel_at(dock,16,20,64,64,0x274763,15);lv_obj_set_style_bg_color(art,col(0x3a6289),0);lv_obj_t*note=label(art,LV_SYMBOL_AUDIO,0,0,&lv_font_montserrat_28,accent);lv_obj_center(note);
 label(dock,"NOW PLAYING",95,11,&lv_font_montserrat_14,muted);music_title=label(dock,"No track selected",94,33,&lv_font_montserrat_20,ink);label_limit(music_title,214);music_status=label(dock,"STOPPED",95,63,&lv_font_montserrat_14,muted);label_limit(music_status,214);
 for(int i=0;i<10;i++){bars[i]=lv_bar_create(dock);lv_obj_set_pos(bars[i],314+i*5,25);lv_obj_set_size(bars[i],3,60);lv_bar_set_range(bars[i],0,100);lv_bar_set_value(bars[i],0,LV_ANIM_OFF);lv_obj_set_style_bg_color(bars[i],col(raised),0);lv_obj_set_style_bg_color(bars[i],col(i<5?accent:blue),LV_PART_INDICATOR);lv_obj_set_style_radius(bars[i],3,LV_PART_INDICATOR);}
 button(dock,"Prev",380,8,65,43,on_job,(void*)JOB_PREVIOUS);
 seek_back_button=button(dock,"-15s",451,8,65,43,on_job,(void*)JOB_SEEK_BACK);
 music_toggle=button(dock,"Play",522,8,85,43,on_play,NULL);lv_obj_set_style_bg_color(music_toggle,col(0x225d70),0);outline(music_toggle,0x3c8d9b,1);
 seek_forward_button=button(dock,"+15s",613,8,65,43,on_job,(void*)JOB_SEEK_FORWARD);
 button(dock,"Next",684,8,65,43,on_job,(void*)JOB_NEXT);
 lv_obj_t *shuffle=button(dock,"Shuffle off",755,8,95,43,on_shuffle_toggle,NULL);music_shuffle_label=lv_obj_get_child(shuffle,0);lv_obj_set_style_text_font(music_shuffle_label,&lv_font_montserrat_14,0);lv_obj_set_width(music_shuffle_label,90);lv_label_set_long_mode(music_shuffle_label,LV_LABEL_LONG_WRAP);lv_obj_set_style_text_align(music_shuffle_label,LV_TEXT_ALIGN_CENTER,0);
 lv_obj_t*lib=button(dock,"Library",856,8,102,43,on_music,NULL);music_toggle_label=lv_obj_get_child(lib,0);lv_obj_set_style_text_font(music_toggle_label,&lv_font_montserrat_14,0);lv_obj_set_width(music_toggle_label,92);lv_label_set_long_mode(music_toggle_label,LV_LABEL_LONG_WRAP);lv_obj_set_style_text_align(music_toggle_label,LV_TEXT_ALIGN_CENTER,0);
 button(dock,"-",380,57,52,43,on_volume_adjust,(void*)(intptr_t)-10);volume_value_label=label(dock,"Vol 55%",438,70,&lv_font_montserrat_14,muted);lv_obj_set_width(volume_value_label,104);lv_obj_set_style_text_align(volume_value_label,LV_TEXT_ALIGN_CENTER,0);button(dock,"+",548,57,52,43,on_volume_adjust,(void*)(intptr_t)10);
 button(dock,"Sound",612,57,140,43,show_music_eq,NULL);button(dock,"Photos",758,57,200,43,on_job,(void*)JOB_SD_PICTURES);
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
    button(setup,"Voice sound",815,10,185,34,jump_voice_sound,NULL);
    form_info=label(setup,"",24,50,&lv_font_montserrat_14,muted);lv_obj_set_width(form_info,976);
    ap_status_label=label(setup,"",24,72,&lv_font_montserrat_14,accent);lv_obj_set_width(ap_status_label,976);
    fields=panel_at(setup,24,100,976,414,panel,12);
    lv_obj_add_flag(fields,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(fields,LV_DIR_VER);lv_obj_set_style_pad_all(fields,12,0);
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
        if(i<14)inputs[i]=t;else if(i==14)weather_city_input=t;else if(i==15)weather_country_input=t;else timezone_input=t;
    }

    label(fields,"DEVICE CONTROLS",8,684,&lv_font_montserrat_20,accent);
    label(fields,"Volume",8,722,&lv_font_montserrat_14,muted);volume_slider=lv_slider_create(fields);lv_obj_set_pos(volume_slider,8,753);lv_obj_set_width(volume_slider,420);lv_slider_set_range(volume_slider,0,100);
    label(fields,"Display brightness",480,722,&lv_font_montserrat_14,muted);brightness_slider=lv_slider_create(fields);lv_obj_set_pos(brightness_slider,480,753);lv_obj_set_width(brightness_slider,420);lv_slider_set_range(brightness_slider,10,100);
    label(fields,"Speak replies",8,797,&lv_font_montserrat_20,ink);speak_switch=lv_switch_create(fields);lv_obj_set_pos(speak_switch,210,795);
    label(fields,"Polish STT / replies",480,797,&lv_font_montserrat_20,ink);lang_switch=lv_switch_create(fields);lv_obj_set_pos(lang_switch,746,795);
    label(fields,"Enable wake phrase",8,851,&lv_font_montserrat_20,ink);wake_switch=lv_switch_create(fields);lv_obj_set_pos(wake_switch,250,849);
    label(fields,"Off while playing music or in Settings",480,856,&lv_font_montserrat_14,muted);

    label(fields,"CAMERA",8,914,&lv_font_montserrat_20,accent);
    label(fields,"Brightness",8,951,&lv_font_montserrat_14,muted);camera_brightness_slider=lv_slider_create(fields);lv_obj_set_pos(camera_brightness_slider,8,982);lv_obj_set_width(camera_brightness_slider,420);lv_slider_set_range(camera_brightness_slider,0,100);
    label(fields,"Contrast",480,951,&lv_font_montserrat_14,muted);camera_contrast_slider=lv_slider_create(fields);lv_obj_set_pos(camera_contrast_slider,480,982);lv_obj_set_width(camera_contrast_slider,420);lv_slider_set_range(camera_contrast_slider,0,100);
    label(fields,"Saturation",8,1026,&lv_font_montserrat_14,muted);camera_saturation_slider=lv_slider_create(fields);lv_obj_set_pos(camera_saturation_slider,8,1057);lv_obj_set_width(camera_saturation_slider,420);lv_slider_set_range(camera_saturation_slider,0,100);
    label(fields,"Mirror image",480,1026,&lv_font_montserrat_20,ink);camera_hflip_switch=lv_switch_create(fields);lv_obj_set_pos(camera_hflip_switch,690,1024);
    label(fields,"Vertical flip",480,1072,&lv_font_montserrat_20,ink);camera_vflip_switch=lv_switch_create(fields);lv_obj_set_pos(camera_vflip_switch,690,1070);

    label(fields,"HARDWARE TESTS",8,1130,&lv_font_montserrat_20,accent);
    button(fields,"Speaker tones",8,1167,214,48,settings_job,(void*)JOB_TEST_SPEAKER);
    button(fields,"Mic + playback",232,1167,214,48,settings_job,(void*)JOB_TEST_MIC);
    button(fields,"Camera preview",456,1167,214,48,settings_job,(void*)JOB_TEST_CAMERA);
    button(fields,"Hector voice",680,1167,220,48,settings_job,(void*)JOB_TEST_VOICE);

    label(fields,"MICROSD",8,1242,&lv_font_montserrat_20,accent);
    sd_status_label=label(fields,"Checking card...",8,1278,&lv_font_montserrat_14,muted);lv_obj_set_width(sd_status_label,892);
    button(fields,"Card status",8,1312,214,48,settings_job,(void*)JOB_SD_STATUS);
    button(fields,"Take photo",232,1312,214,48,settings_job,(void*)JOB_CAPTURE_PHOTO);
    button(fields,"Browse pictures",456,1312,214,48,settings_job,(void*)JOB_SD_PICTURES);
    button(fields,"Refresh card",680,1312,220,48,settings_job,(void*)JOB_SD_REFRESH);
    label(fields,"FAT32 folders: /music (MP3/WAV), /pictures (JPEG), /photos (camera captures).",8,1371,&lv_font_montserrat_14,muted);

    label(fields,"QNAP / NETWORK MUSIC",8,1420,&lv_font_montserrat_20,accent);
    nas_host_input=field(fields,"QNAP private IPv4",8,1456,15,false);
    nas_share_input=field(fields,"Shared folder name",480,1456,63,false);
    nas_user_input=field(fields,"QNAP user",8,1532,63,false);
    nas_password_input=field(fields,"QNAP password",480,1532,64,true);
    nas_folders_input=field(fields,"Selected music folders (semicolon separated)",8,1608,255,false);
    label(fields,"Use network music by default",480,1636,&lv_font_montserrat_20,ink);network_source_switch=lv_switch_create(fields);lv_obj_set_pos(network_source_switch,790,1634);
    label(fields,"Shuffle by default",480,1682,&lv_font_montserrat_20,ink);shuffle_switch=lv_switch_create(fields);lv_obj_set_pos(shuffle_switch,720,1680);
    button(fields,"Discover / select QNAP folders",8,1688,420,48,discover_qnap,NULL);
    label(fields,"For network playback the local Hector companion must be running. Credentials stay on your LAN.",8,1750,&lv_font_montserrat_14,muted);

    label(fields,"VOICE SOUND",8,1800,&lv_font_montserrat_20,accent);
    voice_pitch_label=label(fields,"Pitch / speed: 100%",8,1838,&lv_font_montserrat_14,muted);
    voice_pitch_slider=lv_slider_create(fields);lv_obj_set_pos(voice_pitch_slider,8,1868);lv_obj_set_width(voice_pitch_slider,420);lv_slider_set_range(voice_pitch_slider,80,110);
    voice_warmth_label=label(fields,"Warmth: 0%",480,1838,&lv_font_montserrat_14,muted);
    voice_warmth_slider=lv_slider_create(fields);lv_obj_set_pos(voice_warmth_slider,480,1868);lv_obj_set_width(voice_warmth_slider,420);lv_slider_set_range(voice_warmth_slider,0,100);
    lv_obj_add_event_cb(voice_pitch_slider,voice_slider_changed,LV_EVENT_VALUE_CHANGED,NULL);
    lv_obj_add_event_cb(voice_warmth_slider,voice_slider_changed,LV_EVENT_VALUE_CHANGED,NULL);
    label(fields,"Lower pitch also slows speech. Warmth softens high frequencies. Music is unaffected.",8,1903,&lv_font_montserrat_14,muted);
    button(fields,"Apply & test voice",8,1934,300,48,apply_voice_sound,NULL);
    button(fields,"Hector voice",322,1934,300,48,settings_job,(void*)JOB_TEST_VOICE);

    button(setup,"Back",24,530,160,50,show_home,NULL);
    button(setup,"Display check",198,530,190,50,open_display_test,NULL);
    button(setup,"Toggle setup AP",402,530,250,50,on_setup_ap,NULL);
    connect_button=button(setup,"Save & Connect",666,530,334,50,save,NULL);
    diagnostic=panel_at(setup,48,24,928,552,panel,18);outline(diagnostic,accent,2);
    label(diagnostic,"Hardware / media test",24,15,&lv_font_montserrat_28,accent);
    diagnostic_text=label(diagnostic,"",24,53,&lv_font_montserrat_20,ink);lv_obj_set_size(diagnostic_text,880,96);lv_label_set_long_mode(diagnostic_text,LV_LABEL_LONG_DOT);
    diagnostic_content=panel_at(diagnostic,170,152,588,294,panel,0);
    diagnostic_save=button(diagnostic,"Save photo",24,470,180,52,diagnostic_action,(void*)JOB_YES);
    diagnostic_retake=button(diagnostic,"Retake",218,470,150,52,diagnostic_action,(void*)JOB_NO);
    diagnostic_capture=button(diagnostic,"Take photo",24,470,180,52,diagnostic_action,(void*)JOB_CAPTURE_PHOTO);
    diagnostic_gallery=button(diagnostic,"Gallery",218,470,150,52,diagnostic_action,(void*)JOB_SD_PICTURES);
    diagnostic_back=button(diagnostic,"Back to settings",684,470,220,52,diagnostic_close,NULL);
    hidden(diagnostic,true);hidden(setup,true);
    keyboard=lv_keyboard_create(screen);lv_obj_set_size(keyboard,1024,285);lv_obj_align(keyboard,LV_ALIGN_BOTTOM_MID,0,0);lv_obj_add_event_cb(keyboard,key_event,LV_EVENT_ALL,NULL);hidden(keyboard,true);
    ui_heap_checkpoint("settings created");return true;
}

