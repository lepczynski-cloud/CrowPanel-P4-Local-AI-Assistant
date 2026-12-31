#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"
#include "weather_data.h"
#include "dashboard_data.h"
#define APP_NAME "Hector | Local Desk AI Pro"
#define ASK_MAX 384
#define ANSWER_MAX 4096
#define RATE 16000
#define RECORD_SECONDS 5
#define MEDIA_MAX 32
#define PIC_W 588
#define PIC_H 294
#define PIC_BYTES (PIC_W*PIC_H*2)

typedef struct {
    char ssid[33], password[65], host[16], port[6], token[128];
    char chat[96], vision[96], stt[96], tts[96], voice[64];
    bool speak, polish;
    int volume, brightness;
    char wake_phrase[48], companion_host[16], companion_token[128];
    char weather_host[16];
    char timezone[80];
    bool wake_enabled;
    // Current settings_v5 fields; older v1-v4 blobs are migrated in main.c.
    char weather_city[64], weather_country[3];
    int camera_brightness, camera_contrast, camera_saturation;
    bool camera_hflip, camera_vflip;
    bool music_network_default, music_shuffle;
    char nas_host[16], nas_share[64], nas_user[64], nas_password[65];
    char nas_folders[256];
} settings_t;
typedef enum { JOB_CHAT, JOB_VOICE, JOB_VISION, JOB_HEALTH, JOB_CONNECT,
 JOB_LIBRARY, JOB_SELECT, JOB_PAUSE, JOB_RESUME, JOB_NEXT, JOB_PREVIOUS,
 JOB_WEATHER, JOB_DASHBOARD, JOB_CLOCK, JOB_YES, JOB_NO, JOB_SD, JOB_CLEAR,
 JOB_SETUP_AP, JOB_TEST_SPEAKER, JOB_TEST_MIC, JOB_TEST_CAMERA, JOB_TEST_VOICE,
 JOB_SHUFFLE, JOB_NAS_DISCOVER, JOB_SD_STATUS, JOB_SD_PICTURES, JOB_SAVE_PHOTO,
 JOB_SD_PICTURE_SELECT, JOB_CAPTURE_PHOTO, JOB_SD_REFRESH, JOB_CAMERA_STOP, JOB_SEEK_BACK, JOB_SEEK_FORWARD, JOB_SD_PICTURE_PAGE } job_kind_t;
typedef struct {job_kind_t kind; char prompt[ASK_MAX]; settings_t cfg;} job_t;
extern settings_t settings;
void settings_load(void);
int voice_pitch_get(void);
int voice_warmth_get(void);
bool voice_profile_save(int pitch, int warmth);
void settings_get(settings_t *out);
bool settings_save(const settings_t *cfg);
bool settings_valid(const settings_t *cfg);
bool local_ip(const char *s);
bool wifi_start(const settings_t *cfg);
bool wifi_ready(void);
bool setup_ap_start(void);
void setup_ap_stop(void);
bool setup_ap_active(void);
void setup_ap_describe(char *out, size_t cap);
bool submit(job_kind_t kind, const char *prompt);
void report(const char *state, const char *text, bool busy);
void state_read(char *state, char *text, bool *busy);
void wake_suspend(bool suspend);
bool confirmation_pending(void);
bool photo_confirmation_pending(void);
bool resume_confirmation_pending(void);
bool ui_boot_splash(const char *message);
void ui_boot_status(const char *message);
bool ui_init(void);
bool ui_home_rendered(void);
esp_err_t board_display_init(void);
esp_err_t board_touch_init(void);
esp_err_t board_audio_init(void);
void board_brightness(int percent);
void board_volume(int percent);
bool board_audio_ready(void);
bool board_speaker_test(char *out, size_t cap);
bool board_microphone_test(char *out, size_t cap, bool playback);
void board_camera_configure(int brightness, int contrast, int saturation, bool hflip, bool vflip);
bool board_camera_test(uint8_t *rgb565, size_t bytes, char *out, size_t cap);
bool board_camera_stream_start(char *out, size_t cap);
bool board_camera_stream_frame(uint8_t *rgb565, size_t bytes);
void board_camera_stream_stop(void);
bool board_camera_stream_active(void);
uint8_t *board_record(size_t *size);
uint8_t *board_record_utterance(size_t *size, bool *no_speech);
uint8_t *board_record_seconds(size_t *size, unsigned seconds, unsigned *peak);
bool board_play(const uint8_t *wav, size_t size);
bool board_play_voice(const uint8_t *wav, size_t size);
void board_voice_begin(void);
void board_voice_stop(void);
void board_voice_end(void);
bool board_voice_active(void);
bool board_voice_cancelled(void);
const char *board_camera_last_error(void);
bool board_stream_begin(void);
bool board_stream_write(const int16_t *mono, size_t frames);
void board_stream_end(void);
uint8_t *board_snapshot(size_t *size);
bool ai_dashboard(const settings_t *s, char *out, size_t cap);
bool ai_health(const settings_t *s, char *out, size_t cap);
bool ai_chat(const settings_t *s, const char *question, const uint8_t *jpg, size_t jpg_len, char *out, size_t cap);
bool ai_transcribe(const settings_t *s, const uint8_t *wav, size_t len, char *out, size_t cap);
bool ai_transcribe_wake(const settings_t *s, const uint8_t *wav, size_t len, char *out, size_t cap);
bool ai_speak(const settings_t *s, const char *text);
const char *ai_last_error(void);
void ai_clear_history(void);

typedef enum { VIEW_CHAT, VIEW_CARDS, VIEW_PICTURE, VIEW_CLOCK, VIEW_WEATHER, VIEW_GALLERY } view_kind_t;
typedef dashboard_card_t card_t;
typedef struct { unsigned revision; view_kind_t kind; char title[80]; unsigned count; card_t cards[6]; weather_t weather; } visual_t;
void visual_init(void);
void visual_clear(void);
void visual_cards(const char *title, const card_t *cards, unsigned count);
void visual_clock(void);
void visual_gallery(const char *title, const card_t *cards, unsigned count);
void visual_weather(const weather_t *weather);
bool visual_weather_active(void);
void visual_picture(const char *title, const uint8_t *bytes);
void visual_read(visual_t *out, uint8_t *image, unsigned last_revision);
void clock_text(char *out, size_t cap);
void timer_text(char *out, size_t cap);
bool timer_set(unsigned seconds);
void timer_cancel(void);
bool timer_due(void);
uint8_t *companion_get(const settings_t *s, const char *path, size_t limit, size_t *n);
bool companion_clock(const settings_t *s);
bool companion_picture(const settings_t *s, const char *query, char *out, size_t cap);
bool companion_dashboard(const settings_t *s, char *out, size_t cap);
bool weather_show(const settings_t *s, char *out, size_t cap);
void weather_auto_refresh(const settings_t *s);
bool weather_time_sync(void);
void url_encode(const char *src,char *out,size_t cap);

typedef enum { LIB_TRACKS, LIB_PLAYLISTS, LIB_SD, LIB_NAS_FOLDERS } library_kind_t;
typedef struct { char id[25], title[96], path[256]; } track_t;
typedef struct {
    unsigned revision, count, total, offset, position, level;
    int playing_index;
    bool active, paused, sd_ready, shuffle;
    uint64_t sd_total_bytes, sd_free_bytes;
    unsigned sd_music_count, sd_picture_count;
    library_kind_t kind;
    char title[96], error[120];
    char items[MEDIA_MAX][96];
} media_view_t;
void media_init(void);
void media_read(media_view_t *out);
bool media_active(void);
bool media_pause(void);
bool media_resume(const settings_t *s);
bool media_start(const settings_t *s, library_kind_t preferred, const char *query, bool fallback, char *out, size_t cap);
bool media_play_default(const settings_t *s, char *out, size_t cap);
bool media_seek(const settings_t *s, int seconds);
void music_eq_get(int *bass,int *mid,int *treble);
void music_eq_set(int bass,int mid,int treble);
bool music_eq_save(void);
void music_eq_load(void);
bool media_step(const settings_t *s, int direction);
bool media_load(const settings_t *s, library_kind_t kind, const char *query, unsigned offset);
bool media_select(const settings_t *s, unsigned index);
bool media_first(char *out,size_t cap);
bool media_folder_at(unsigned index, char *out, size_t cap);
void media_set_shuffle(bool enabled);
bool media_shuffle_enabled(void);
bool media_sd_mount(void);

typedef struct {
    bool mounted;
    uint64_t total_bytes, free_bytes;
    unsigned music_count, picture_count;
    char detail[96];
} storage_status_t;
bool storage_mount(void);
bool storage_refresh(void);
void storage_status(storage_status_t *out);
bool storage_status_cards(char *out, size_t cap);
bool storage_save_camera_photo(char *out, size_t cap);
bool storage_save_jpeg(const uint8_t *jpeg, size_t jpeg_size, char *out, size_t cap);
bool storage_preview_jpeg(const uint8_t *jpeg, size_t jpeg_size, const char *title, char *out, size_t cap);
bool storage_select_picture(unsigned index, char *out, size_t cap);
bool storage_picture_page(int direction, char *out, size_t cap);
bool storage_list_pictures(const char *query, char *out, size_t cap);
bool storage_show_picture(const char *query, char *out, size_t cap);
