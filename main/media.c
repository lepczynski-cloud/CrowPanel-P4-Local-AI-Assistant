#include "app.h"
#include "commands.h"
#include "music_eq.h"
#include <limits.h>

#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "media";
static SemaphoreHandle_t lock;
static track_t browse[MEDIA_MAX], queue[MEDIA_MAX];
static unsigned count, total, offset, qcount, qindex, revision, position, level;
static library_kind_t kind, queue_kind;
static atomic_bool active, stop;
static bool paused, sd_ready, shuffle_enabled, mp3_ready, mp3_registration_attempted;
static char title[96], error[120];
static settings_t player_cfg;
static music_eq_state_t eq_state;

static void take(void) { if (lock) xSemaphoreTake(lock, portMAX_DELAY); }
static void give(void) { if (lock) xSemaphoreGive(lock); }

void media_init(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();
    mp3_ready = false;
    mp3_registration_attempted = false;
    ESP_LOGI(TAG, "Media state ready; MP3 decoder registration deferred until first MP3 playback");
}

static bool ensure_mp3_decoder(void)
{
    if (mp3_ready) return true;
    if (mp3_registration_attempted) return false;
    mp3_registration_attempted = true;

    /*
     * Registering the codec libraries can allocate internal state and call
     * component constructors. Do it only when the user actually starts an
     * MP3, never on the critical path between the splash and the home screen.
     */
    const esp_audio_err_t frame_result = esp_audio_dec_register_default();
    const esp_audio_err_t simple_result = esp_audio_simple_dec_register_default();
    mp3_ready = frame_result == ESP_AUDIO_ERR_OK && simple_result == ESP_AUDIO_ERR_OK;
    if (!mp3_ready) {
        ESP_LOGW(TAG, "MP3 decoder registration returned frame=%d simple=%d",
                 frame_result, simple_result);
    } else {
        ESP_LOGI(TAG, "MP3 decoder registered on demand");
    }
    return mp3_ready;
}

bool media_active(void) { return atomic_load(&active); }
void media_set_shuffle(bool enabled) { if (!lock) { shuffle_enabled = enabled; return; } take(); shuffle_enabled = enabled; revision++; give(); }
bool media_shuffle_enabled(void) { if (!lock) return shuffle_enabled; take(); bool enabled = shuffle_enabled; give(); return enabled; }

void media_read(media_view_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    storage_status_t storage = {0};
    storage_status(&storage);
    if (!lock) return;
    take();
    out->revision = revision;
    out->playing_index=-1;
    out->count = count;
    out->total = total;
    out->offset = offset;
    out->position = position;
    out->level = level;
    out->active = media_active();
    out->paused = paused;
    out->sd_ready = sd_ready || storage.mounted;
    out->shuffle = shuffle_enabled;
    out->kind = kind;
    out->sd_total_bytes = storage.total_bytes;
    out->sd_free_bytes = storage.free_bytes;
    out->sd_music_count = storage.music_count;
    out->sd_picture_count = storage.picture_count;
    snprintf(out->title, sizeof(out->title), "%s", title);
    snprintf(out->error, sizeof(out->error), "%s", error);
    for (unsigned i = 0; i < count; ++i) {
        snprintf(out->items[i],sizeof(out->items[i]),"%s",browse[i].title);
        if((out->active||paused)&&qindex<qcount&&kind==queue_kind&&
           ((kind==LIB_SD&&!strcmp(browse[i].path,queue[qindex].path))||
            (kind==LIB_TRACKS&&browse[i].id[0]&&!strcmp(browse[i].id,queue[qindex].id))))out->playing_index=(int)i;
    }
    give();
}

bool media_folder_at(unsigned index, char *out, size_t cap)
{
    if (!out || !cap || !lock) return false;
    take();
    bool ok = kind == LIB_NAS_FOLDERS && index < count;
    if (ok) {
        const char *path = browse[index].path[0] ? browse[index].path : browse[index].title;
        size_t len = strlen(path);
        if (len >= cap) ok = false;
        else memcpy(out, path, len + 1);
    }
    if (!ok) out[0] = '\0';
    give();
    return ok;
}

bool media_sd_mount(void)
{
    const bool ready = storage_mount();
    if (lock) {
        take();
        sd_ready = ready;
        revision++;
        give();
    }
    return ready;
}

static bool query_match(const char *text, const char *query)
{
    if (!query || !*query) return true;
    if (!text) return false;
    const size_t n = strlen(query);
    for (const char *p = text; *p; ++p) if (!strncasecmp(p, query, n)) return true;
    char a[384],b[384];normalize(text,a,sizeof a);normalize(query,b,sizeof b);return b[0]&&strstr(a,b)!=NULL;
}

static bool playable_extension(const char *name)
{
    const char *ext = strrchr(name ? name : "", '.');
    return ext && (!strcasecmp(ext, ".wav") || !strcasecmp(ext, ".mp3"));
}

static int compare_track(const void *a, const void *b)
{
    return strcasecmp(((const track_t *)a)->title, ((const track_t *)b)->title);
}

static void scan_sd(const char *dir, const char *query, track_t *items, unsigned *n, unsigned depth)
{
    if (depth > 7 || *n >= MEDIA_MAX) return;
    DIR *handle = opendir(dir);
    if (!handle) return;
    struct dirent *entry;
    while (*n < MEDIA_MAX && (entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char path[320];
        if (snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_sd(path, query, items, n, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !playable_extension(entry->d_name)) continue;
        const char *relative = path;
        const char *root = "/sdcard/music/";
        if (!strncmp(relative, root, strlen(root))) relative += strlen(root);
        if (!query_match(entry->d_name, query) && !query_match(relative, query)) continue;
        const char *extension = strrchr(relative, '.');
        track_t *track = &items[*n];
        const size_t path_len = strlen(path);
        if (path_len >= sizeof(track->path)) continue;
        // Never truncate the path used for playback. Only the display title
        // may be shortened, and not in the middle of a UTF-8 character.
        size_t title_len = extension ? (size_t)(extension - relative) : strlen(relative);
        if (title_len >= sizeof(track->title)) {
            title_len = sizeof(track->title) - 1;
            while (title_len && ((unsigned char)relative[title_len] & 0xc0U) == 0x80U) title_len--;
        }
        memcpy(track->path, path, path_len + 1);
        memcpy(track->title, relative, title_len);
        track->title[title_len] = '\0';
        ++*n;
    }
    closedir(handle);
}

static bool safe_id(const char *text)
{
    if (!text || strlen(text) != 24) return false;
    for (; *text; ++text) if (!((*text >= '0' && *text <= '9') || (*text >= 'a' && *text <= 'f'))) return false;
    return true;
}

static unsigned parse_tracks(cJSON *json, track_t *list)
{
    cJSON *item, *array = cJSON_GetObjectItemCaseSensitive(json, "items");
    unsigned n = 0;
    cJSON_ArrayForEach(item, array) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "title"));
        const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "path"));
        if (n == MEDIA_MAX) break;
        if (safe_id(id) && name && *name) {
            snprintf(list[n].id, sizeof(list[n].id), "%s", id);
            snprintf(list[n].title, sizeof(list[n].title), "%s", name);
            if (path) snprintf(list[n].path, sizeof(list[n].path), "%s", path);
            n++;
        }
    }
    return n;
}

bool media_load(const settings_t *settings, library_kind_t requested, const char *query, unsigned requested_offset)
{
    track_t *list = calloc(MEDIA_MAX, sizeof(track_t));
    if (!list) return false;
    unsigned n = 0, available = 0;
    bool ok = false;
    if (requested == LIB_SD) {
        requested_offset = 0;
        if (media_sd_mount()) {
            scan_sd("/sdcard/music", query, list, &n, 0);
            qsort(list, n, sizeof(track_t), compare_track);
            available = n;
            storage_refresh();
            ok = true;
        }
    } else {
        char encoded[ASK_MAX * 3], path[ASK_MAX * 3 + 120];
        url_encode(query ? query : "", encoded, sizeof(encoded));
        if (requested == LIB_NAS_FOLDERS) snprintf(path, sizeof(path), "/v1/folders?offset=%u", requested_offset);
        else snprintf(path, sizeof(path), "/v1/catalog?kind=%s&offset=%u&q=%s",
                      requested == LIB_PLAYLISTS ? "playlists" : "music", requested_offset, encoded);
        size_t bytes = 0;
        uint8_t *response = companion_get(settings, path, 32768, &bytes);
        if (response) {
            cJSON *json = cJSON_ParseWithLength((char *)response, bytes);
            free(response);
            if (json && cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(json, "items"))) {
                n = parse_tracks(json, list);
                cJSON *value = cJSON_GetObjectItemCaseSensitive(json, "total");
                available = cJSON_IsNumber(value) && value->valueint >= 0 ? (unsigned)value->valueint : n;
                ok = true;
            }
            cJSON_Delete(json);
        }
    }
    take();
    kind = requested;
    count = n;
    total = available;
    offset = requested_offset;
    memcpy(browse, list, n * sizeof(track_t));
    error[0] = 0;
    revision++;
    give();
    free(list);
    return ok;
}

bool media_first(char *out, size_t cap)
{
    take();
    const bool found = count > 0;
    if (found) snprintf(out, cap, "%s", browse[0].title);
    give();
    return found;
}

static void progress(const int16_t *samples, size_t n, unsigned frames)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        const int value = samples[i];
        sum += (unsigned)(value < 0 ? -value : value);
    }
    take();
    position = frames / RATE;
    level = n ? (sum / n) * 100U / 8000U : 0;
    if (level > 100) level = 100;
    give();
}

static bool send_pcm(const int16_t *samples, size_t n, unsigned *frames)
{
    if (atomic_load(&stop)) return false;
    int16_t shaped[256];
    while(n){
        if(atomic_load(&stop))return false;
        size_t chunk=n>256?256:n;int bass,mid,treble;music_eq_get(&bass,&mid,&treble);
        music_eq_apply(&eq_state,samples,shaped,chunk,bass,mid,treble);
        if(!board_stream_write(shaped,chunk))return false;
        *frames+=(unsigned)chunk;progress(shaped,chunk,*frames);
        samples+=chunk;n-=chunk;
    }
    return true;
}

static void nas_headers(esp_http_client_handle_t client, const settings_t *settings)
{
    if (!settings->nas_host[0]) return;
    esp_http_client_set_header(client, "X-Hector-NAS-Host", settings->nas_host);
    esp_http_client_set_header(client, "X-Hector-NAS-Share", settings->nas_share);
    esp_http_client_set_header(client, "X-Hector-NAS-User", settings->nas_user);
    esp_http_client_set_header(client, "X-Hector-NAS-Password", settings->nas_password);
    esp_http_client_set_header(client, "X-Hector-NAS-Folders", settings->nas_folders);
}

static bool network_play(const track_t *track, unsigned start, unsigned *frames)
{
    char url[180], auth[160];
    const char *host = player_cfg.companion_host[0] ? player_cfg.companion_host : player_cfg.host;
    if (!local_ip(host) || strlen(player_cfg.companion_token) < 16 || !safe_id(track->id) || !wifi_ready()) return false;
    snprintf(url, sizeof(url), "http://%s:8090/v1/pcm?id=%s&start=%u", host, track->id, start);
    snprintf(auth, sizeof(auth), "Bearer %s", player_cfg.companion_token);
    const esp_http_client_config_t config = {.url = url, .timeout_ms = 3500, .disable_auto_redirect = true, .buffer_size = 4096};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    esp_http_client_set_header(client, "Authorization", auth);
    nas_headers(client, &player_cfg);
    bool ok = false, opened = false;
    int16_t data[1024];
    size_t used = 0;
    *frames = start * RATE;
    if (esp_http_client_open(client, 0) != ESP_OK) goto done;
    esp_http_client_fetch_headers(client);
    if (esp_http_client_get_status_code(client) != 200 || atomic_load(&stop)) goto done;
    if (!board_stream_begin()) goto done;
    opened = true;
    while (!atomic_load(&stop)) {
        const int read = esp_http_client_read(client, (char *)data + used, sizeof(data) - used);
        if (read < 0) break;
        if (read == 0) {
            ok = used == 0 && (*frames > start * RATE || start > 0) && esp_http_client_is_complete_data_received(client);
            break;
        }
        used += (size_t)read;
        const size_t even = used & ~(size_t)1;
        if (even && !send_pcm(data, even / 2, frames)) break;
        const unsigned char extra = ((unsigned char *)data)[used - 1];
        used -= even;
        if (used) ((unsigned char *)data)[0] = extra;
    }
done:
    if (opened) board_stream_end();
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ok;
}

static unsigned little_u16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }
static uint32_t little_u32(const uint8_t *p) { return little_u16(p) | ((uint32_t)little_u16(p + 2) << 16); }

static bool wav_play(const track_t *track, unsigned start, unsigned *frames)
{
    FILE *file = fopen(track->path, "rb");
    if (!file) return false;
    uint8_t header[16];
    unsigned channels = 0, rate = 0;
    uint32_t bytes = 0;
    long data_offset = 0;
    bool opened = false, ok = false;
    if (fread(header, 1, 12, file) != 12 || memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVE", 4)) goto done;
    for (int chunks = 0; chunks < 128 && fread(header, 1, 8, file) == 8; ++chunks) {
        const uint32_t length = little_u32(header + 4);
        const long chunk = ftell(file);
        if (chunk < 0 || length > 0x7ffffff0u || chunk > 0x7fffffffL - (long)length - 1) goto done;
        if (!memcmp(header, "fmt ", 4)) {
            if (length < 16 || fread(header, 1, 16, file) != 16 || little_u16(header) != 1 || little_u16(header + 14) != 16) goto done;
            channels = little_u16(header + 2);
            rate = little_u32(header + 4);
        } else if (!memcmp(header, "data", 4)) {
            bytes = length;
            data_offset = chunk;
            break;
        }
        if (fseek(file, chunk + length + (length & 1U), SEEK_SET) != 0) goto done;
    }
    if ((channels != 1 && channels != 2) || rate < 8000 || rate > 48000 || !bytes || bytes % (2U * channels)) goto done;
    const uint64_t skip = (uint64_t)start * rate * channels * 2U;
    if (skip >= bytes) { *frames=(unsigned)(((uint64_t)bytes*RATE)/(rate*channels*2U)); ok=true; goto done; }
    if (fseek(file, data_offset + (long)skip, SEEK_SET) != 0 || atomic_load(&stop) || !board_stream_begin()) goto done;
    opened = true;
    uint32_t left = bytes - (uint32_t)skip;
    *frames = start * RATE;
    unsigned phase = 0;
    int16_t output[512];
    size_t output_count = 0;
    while (left && !atomic_load(&stop)) {
        if (fread(header, 1, 2U * channels, file) != 2U * channels) break;
        left -= 2U * channels;
        int32_t value = (int16_t)little_u16(header);
        if (channels == 2) value = (value + (int16_t)little_u16(header + 2)) / 2;
        phase += RATE;
        while (phase >= rate) {
            output[output_count++] = (int16_t)value;
            phase -= rate;
            if (output_count == 512) {
                if (!send_pcm(output, output_count, frames)) goto done;
                output_count = 0;
            }
        }
    }
    if (output_count && !atomic_load(&stop) && !send_pcm(output, output_count, frames)) goto done;
    ok = left == 0;
done:
    if (opened) board_stream_end();
    fclose(file);
    return ok;
}

typedef struct {
    unsigned rate;
    unsigned channels;
    unsigned phase;
    uint64_t skip_output;
    uint64_t generated_output;
    int16_t output[512];
    size_t output_count;
    unsigned *frames;
} resampler_t;

static bool resample_pcm(resampler_t *resampler, const uint8_t *pcm, size_t bytes)
{
    if (!resampler->rate || (resampler->channels != 1 && resampler->channels != 2) || bytes % (2U * resampler->channels)) return false;
    const int16_t *samples = (const int16_t *)pcm;
    const size_t source_frames = bytes / (2U * resampler->channels);
    for (size_t frame = 0; frame < source_frames; ++frame) {
        int32_t value = samples[frame * resampler->channels];
        if (resampler->channels == 2) value = (value + samples[frame * 2 + 1]) / 2;
        resampler->phase += RATE;
        while (resampler->phase >= resampler->rate) {
            resampler->phase -= resampler->rate;
            if (resampler->generated_output++ < resampler->skip_output) continue;
            resampler->output[resampler->output_count++] = (int16_t)value;
            if (resampler->output_count == 512) {
                if (!send_pcm(resampler->output, resampler->output_count, resampler->frames)) return false;
                resampler->output_count = 0;
            }
        }
    }
    return true;
}

static bool mp3_play(const track_t *track, unsigned start, unsigned *frames)
{
    if (!ensure_mp3_decoder()) return false;
    FILE *file = fopen(track->path, "rb");
    if (!file) return false;
    esp_audio_simple_dec_handle_t decoder = NULL;
    esp_audio_simple_dec_cfg_t decoder_cfg = {
        .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3,
        .dec_cfg = NULL,
        .cfg_size = 0,
        .use_frame_dec = false,
    };
    bool opened = false, ok = false;
    uint8_t *input = malloc(1024);
    uint8_t *output = malloc(8192);
    uint32_t output_capacity = 8192;
    if (!input || !output || esp_audio_simple_dec_open(&decoder_cfg, &decoder) != ESP_AUDIO_ERR_OK) goto done;
    if (!board_stream_begin()) goto done;
    opened = true;
    *frames = start * RATE;
    resampler_t resampler = {.skip_output = (uint64_t)start * RATE, .frames = frames};
    esp_audio_err_t result = ESP_AUDIO_ERR_OK;
    bool decoded_any = false;
    while (!atomic_load(&stop)) {
        const size_t read = fread(input, 1, 1024, file);
        if (!read) {
            ok = decoded_any && feof(file);
            break;
        }
        esp_audio_simple_dec_raw_t raw = {.buffer = input, .len = (uint32_t)read, .eos = read < 1024};
        while (raw.len && !atomic_load(&stop)) {
            esp_audio_simple_dec_out_t decoded = {.buffer = output, .len = output_capacity};
            result = esp_audio_simple_dec_process(decoder, &raw, &decoded);
            if (result == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                uint8_t *larger = realloc(output, decoded.needed_size);
                if (!larger) goto done;
                output = larger;
                output_capacity = decoded.needed_size;
                continue;
            }
            if (result != ESP_AUDIO_ERR_OK || (!raw.consumed && !decoded.decoded_size)) goto done;
            if (decoded.decoded_size) {
                esp_audio_simple_dec_info_t info = {0};
                if (esp_audio_simple_dec_get_info(decoder, &info) != ESP_AUDIO_ERR_OK ||
                    info.bits_per_sample != 16 || !info.sample_rate || info.sample_rate > 96000 ||
                    (info.channel != 1 && info.channel != 2)) goto done;
                if (!resampler.rate) {
                    resampler.rate = info.sample_rate;
                    resampler.channels = info.channel;
                    ESP_LOGI(TAG, "MP3: %u Hz, %u channel(s)", (unsigned)info.sample_rate, (unsigned)info.channel);
                } else if (resampler.rate != info.sample_rate || resampler.channels != info.channel) goto done;
                if (!resample_pcm(&resampler, decoded.buffer, decoded.decoded_size)) goto done;
                decoded_any = true;
            }
            if (raw.consumed > raw.len) goto done;
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
        }
        if (read < 1024) {
            ok = decoded_any;
            break;
        }
    }
    if (resampler.output_count && !atomic_load(&stop)) ok = send_pcm(resampler.output, resampler.output_count, frames) && ok;
    if(ok&&resampler.generated_output<resampler.skip_output)*frames=(unsigned)resampler.generated_output;
done:
    if (opened) board_stream_end();
    if (decoder) esp_audio_simple_dec_close(decoder);
    free(input);
    free(output);
    fclose(file);
    return ok;
}

static bool sd_play(const track_t *track, unsigned start, unsigned *frames)
{
    const char *extension = strrchr(track->path, '.');
    if (extension && !strcasecmp(extension, ".mp3")) return mp3_play(track, start, frames);
    return wav_play(track, start, frames);
}

static void shuffle_tracks(track_t *items, unsigned n, unsigned start)
{
    if (n <= start + 1) return;
    for (unsigned i = n - 1; i > start; --i) {
        const unsigned j = start + (esp_random() % (i - start + 1));
        const track_t temporary = items[i];
        items[i] = items[j];
        items[j] = temporary;
    }
}

static void playback(void *unused)
{
    (void)unused;
    for (;;) {
        take();
        if (qindex >= qcount || atomic_load(&stop)) { give(); break; }
        const track_t track = queue[qindex];
        const unsigned start = position;
        const library_kind_t source = queue_kind;
        snprintf(title, sizeof(title), "%s", track.title);
        error[0] = 0;
        revision++;
        give();
        unsigned frames = start * RATE;
        memset(&eq_state,0,sizeof eq_state);
        const bool ok = source == LIB_SD ? sd_play(&track, start, &frames) : network_play(&track, start, &frames);
        take();
        position = frames / RATE;
        level = 0;
        if (atomic_load(&stop)) { paused = true; give(); break; }
        if (!ok) {
            snprintf(error, sizeof(error), "Playback failed. microSD supports MP3 and PCM16 WAV; check the selected source and audio.");
            paused = true;
            give();
            break;
        }
        if (qindex + 1 >= qcount) {
            position = 0;
            paused = false;
            qindex = 0;
            give();
            break;
        }
        qindex++;
        position = 0;
        give();
    }
    take();
    level = 0;
    atomic_store(&active, false);
    revision++;
    give();
    vTaskDelete(NULL);
}

bool media_pause(void)
{
    if (!media_active()) return true;
    atomic_store(&stop, true);
    for (unsigned i = 0; i < 80 && media_active(); ++i) vTaskDelay(pdMS_TO_TICKS(100));
    return !media_active();
}

bool media_resume(const settings_t *settings)
{
    if (media_active()) return true;
    if (!board_audio_ready()) return false;
    take();
    if (!qcount || qindex >= qcount) { give(); return false; }
    player_cfg = *settings;
    paused = false;
    atomic_store(&stop, false);
    atomic_store(&active, true);
    snprintf(title, sizeof(title), "%s", queue[qindex].title);
    error[0] = 0;
    revision++;
    give();
    if (xTaskCreate(playback, "music", 12288, NULL, 4, NULL) != pdPASS) {
        take();
        atomic_store(&active, false);
        paused = true;
        give();
        return false;
    }
    return true;
}

bool media_seek(const settings_t *settings,int seconds)
{
    const bool playing=media_active();
    if(!media_pause())return false;
    take();
    if(!qcount||qindex>=qcount){give();return false;}
    int64_t target=(int64_t)position+seconds;
    if(target<0)target=0;
    if(target>UINT_MAX/RATE)target=UINT_MAX/RATE;
    position=(unsigned)target;paused=true;revision++;give();
    return !playing||media_resume(settings);
}

bool media_step(const settings_t *settings, int direction)
{
    if (!media_pause()) return false;
    take();
    if (!qcount) { give(); return false; }
    qindex = direction < 0 ? (qindex + qcount - 1) % qcount : (qindex + 1) % qcount;
    position = 0;
    give();
    return media_resume(settings);
}

bool media_select(const settings_t *settings, unsigned index)
{
    if (!media_pause()) return false;
    take();
    if (index >= count || kind == LIB_NAS_FOLDERS) { give(); return false; }
    const track_t selected = browse[index];
    const library_kind_t selected_kind = kind;
    const bool shuffle = shuffle_enabled;
    give();
    if (selected_kind == LIB_PLAYLISTS) {
        char path[80];
        snprintf(path, sizeof(path), "/v1/playlist?id=%s", selected.id);
        size_t bytes = 0;
        uint8_t *response = companion_get(settings, path, 32768, &bytes);
        if (!response) return false;
        track_t *list = calloc(MEDIA_MAX, sizeof(track_t));
        if (!list) { free(response); return false; }
        cJSON *json = cJSON_ParseWithLength((char *)response, bytes);
        free(response);
        const unsigned number = json ? parse_tracks(json, list) : 0;
        cJSON_Delete(json);
        if (!number) { free(list); return false; }
        if (shuffle) shuffle_tracks(list, number, 0);
        take();
        memcpy(queue, list, number * sizeof(track_t));
        qcount = number;
        qindex = 0;
        queue_kind = LIB_TRACKS;
        position = 0;
        give();
        free(list);
    } else {
        take();
        if (shuffle) {
            queue[0] = selected;
            unsigned n = 1;
            for (unsigned x = 0; x < count && n < MEDIA_MAX; ++x) if (x != index) queue[n++] = browse[x];
            qcount = n;
            qindex = 0;
            shuffle_tracks(queue, qcount, 1);
        } else {
            memcpy(queue, browse, count * sizeof(track_t));
            qcount = count;
            qindex = index;
        }
        queue_kind = selected_kind;
        position = 0;
        give();
    }
    return media_resume(settings);
}

// Run on the assistant worker, like all catalog and queue changes.
bool media_start(const settings_t *s, library_kind_t preferred, const char *query,
                 bool fallback, char *out, size_t cap)
{
    const bool named = query && *query;
    const bool network = wifi_ready() && strlen(s->companion_token) >= 16 &&
        local_ip(s->companion_host[0] ? s->companion_host : s->host);
    library_kind_t choices[2] = {preferred, preferred == LIB_SD ? LIB_TRACKS : LIB_SD};
    if(!board_audio_ready()){snprintf(out,cap,"My speaker is not ready. Run Speaker tones in Settings.");return false;}
    for(unsigned attempt=0;attempt<(fallback?2U:1U);attempt++){
        library_kind_t source=choices[attempt];
        if(source!=LIB_SD&&!network)continue;
        if(!media_load(s,source,named?query:"",0))continue;
        char selected[sizeof title]; unsigned index;
        take();
        if(!count){give();continue;}
        index=(!named&&shuffle_enabled)?esp_random()%count:0;
        snprintf(selected,sizeof selected,"%s",browse[index].title);
        give();
        if(media_select(s,index)){
            snprintf(out,cap,"Playing %.95s from %s.",selected,source==LIB_SD?"microSD":"the network library");
            return true;
        }
        snprintf(out,cap,"I found music, but playback could not start. Check the speaker and music status.");return false;
    }
    if(preferred==LIB_SD&&!fallback)snprintf(out,cap,named?"I couldn't find that track on microSD. Try another title.":"I couldn't find any MP3 or WAV files in /music. Check the card or refresh it.");
    else if(!fallback&&!network)snprintf(out,cap,"I need a connected Hector Companion and its token for network music.");
    else snprintf(out,cap,named?"I couldn't find that track. Try a different name or open the music library.":"I couldn't find playable music. Check the microSD /music folder or network library.");
    return false;
}
bool media_play_default(const settings_t *s,char *out,size_t cap)
{
    take();bool have_queue=qcount>0&&qindex<qcount;give();
    if(have_queue){bool ok=media_resume(s);snprintf(out,cap,ok?"Resuming music.":"I couldn't resume the selected track.");return ok;}
    return media_start(s,s->music_network_default?LIB_TRACKS:LIB_SD,"",true,out,cap);
}
