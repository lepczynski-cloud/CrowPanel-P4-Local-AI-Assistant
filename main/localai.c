#include "app.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "esp_random.h"
#include "esp_log.h"
#include "wav.h"
#include "commands.h"

#define JSON_LIMIT (128 * 1024)
#define WAV_LIMIT (8 * 1024 * 1024)
#define HISTORY 3
#define TTS_CHUNK 420

static bool wake_request = false;
static char history_q[HISTORY][ASK_MAX], history_a[HISTORY][ANSWER_MAX];
static unsigned history_count;
static char last_error[192];

const char *ai_last_error(void) { return last_error; }
static void set_error(const char *text) { snprintf(last_error, sizeof last_error, "%s", text ? text : "Unknown AI error."); }
void ai_clear_history(void) { history_count = 0; memset(history_q, 0, sizeof history_q); memset(history_a, 0, sizeof history_a); }

static void keep(const char *q, const char *a)
{
    if (history_count == HISTORY) {
        memmove(history_q, history_q + 1, sizeof history_q[0] * (HISTORY - 1));
        memmove(history_a, history_a + 1, sizeof history_a[0] * (HISTORY - 1));
        history_count--;
    }
    snprintf(history_q[history_count], ASK_MAX, "%s", q);
    snprintf(history_a[history_count], ANSWER_MAX, "%s", a);
    history_count++;
}

static uint8_t *request(const settings_t *s, const char *path, const char *type,
                        const void *body, size_t len, size_t limit, size_t *out, int *status)
{
    *out = 0; *status = 0;
    if (!local_ip(s->host) || !settings_valid(s) || !wifi_ready()) { set_error("LocalAI address or Wi-Fi is not ready."); return NULL; }
    char url[160], auth[160];
    snprintf(url, sizeof url, "http://%s:%s%s", s->host, s->port, path);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = (!body && (!strcmp(path,"/api/resources") || !strcmp(path,"/system") || !strcmp(path,"/version"))) ? 3500 : wake_request ? 8000 : (!strcmp(path,"/v1/audio/speech")||!strcmp(path,"/tts")) ? 25000 : 45000,
        .disable_auto_redirect = true,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { set_error("Cannot create LocalAI HTTP client."); return NULL; }
    uint8_t *r = NULL; bool ok = false;
    esp_http_client_set_method(c, body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
    if (type) esp_http_client_set_header(c, "Content-Type", type);
    if(!strcmp(path,"/v1/audio/speech")||!strcmp(path,"/tts"))esp_http_client_set_header(c,"Accept","audio/wav");
    if (s->token[0]) {
        snprintf(auth, sizeof auth, "Bearer %s", s->token);
        esp_http_client_set_header(c, "Authorization", auth);
    }
    if (esp_http_client_open(c, len) != ESP_OK) { set_error("Cannot connect to LocalAI."); goto done; }
    for (size_t p = 0; p < len;) {
        size_t n = len - p; if (n > 4096) n = 4096;
        int sent = esp_http_client_write(c, (const char *)body + p, n);
        if (sent <= 0) { set_error("LocalAI request upload failed."); goto done; }
        p += (size_t)sent;
    }
    int64_t content = esp_http_client_fetch_headers(c);
    *status = esp_http_client_get_status_code(c);
    if (content > (int64_t)limit) { set_error("LocalAI response is too large."); goto done; }
    size_t cap = content > 0 ? (size_t)content : 8192;
    if (cap > limit) cap = limit;
    if (!cap) cap = 1;
    r = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!r) { set_error("Not enough memory for LocalAI response."); goto done; }
    for (;;) {
        if (*out == cap) {
            if (esp_http_client_is_complete_data_received(c)) break;
            if (cap == limit) { set_error("LocalAI response exceeded the size limit."); goto done; }
            size_t next = cap * 2; if (next > limit) next = limit;
            uint8_t *t = heap_caps_realloc(r, next + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!t) { set_error("Not enough memory to grow LocalAI response."); goto done; }
            r = t; cap = next;
        }
        int n = esp_http_client_read(c, (char *)r + *out, cap - *out);
        if (n < 0) { set_error("LocalAI response read failed."); goto done; }
        if (n == 0) {
            if (!esp_http_client_is_complete_data_received(c)) { set_error("LocalAI closed an incomplete response."); goto done; }
            break;
        }
        *out += (size_t)n;
    }
    r[*out] = 0;
    ok = *status >= 200 && *status < 300;
    if (!ok) {
        char detail[112] = {0};
        size_t used = 0;
        for (size_t i = 0; i < *out && used + 1 < sizeof detail; ++i) {
            unsigned char ch = r[i];
            if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
            if (ch >= 32U && ch < 127U) detail[used++] = (char)ch;
        }
        detail[used] = 0;
        while (used && detail[used - 1] == ' ') detail[--used] = 0;
        snprintf(last_error, sizeof last_error, detail[0] ? "LocalAI HTTP %d: %.100s" : "LocalAI returned HTTP %d.",
                 *status, detail[0] ? detail : "");
    }
done:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (!ok) { free(r); r = NULL; *out = 0; }
    return r;
}

static cJSON *dashboard_json(const settings_t *s,const char *path)
{
    size_t n;int status;
    uint8_t *r=request(s,path,NULL,NULL,0,JSON_LIMIT,&n,&status);
    if(!r)return NULL;
    cJSON *j=cJSON_ParseWithLength((char*)r,n);free(r);return j;
}
bool ai_dashboard(const settings_t *s,char *out,size_t cap)
{
    cJSON *resources=dashboard_json(s,"/api/resources");
    cJSON *system=dashboard_json(s,"/system");
    cJSON *version=dashboard_json(s,"/version");
    card_t cards[6]={0};char title[80];
    unsigned n=dashboard_parse(resources,system,version,s->chat,cards,title,sizeof title);
    cJSON_Delete(resources);cJSON_Delete(system);cJSON_Delete(version);
    if(!n){snprintf(out,cap,"LocalAI resource API unavailable. Check /api/resources and /system permissions.");return false;}
    visual_cards(title,cards,n);
    snprintf(out,cap,"LocalAI dashboard ready. %u live API values displayed.",n);
    return true;
}

static bool has_model(const cJSON *list, const char *id)
{
    if (!id[0] || !cJSON_IsArray(list)) return false;
    const cJSON *e;
    cJSON_ArrayForEach(e, list) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(e, "id");
        if (cJSON_IsString(v) && !strcmp(v->valuestring, id)) return true;
    }
    return false;
}

bool ai_health(const settings_t *s, char *out, size_t cap)
{
    size_t n; int status;
    uint8_t *r = request(s, "/v1/models", NULL, NULL, 0, JSON_LIMIT, &n, &status);
    if (!r) { snprintf(out, cap, "LocalAI unreachable: %s", ai_last_error()); return false; }
    cJSON *j = cJSON_ParseWithLength((char *)r, n); free(r);
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(j, "data");
    bool chat = has_model(d, s->chat), vision = has_model(d, s->vision), stt = has_model(d, s->stt), tts = has_model(d, s->tts);
    snprintf(out, cap, "LocalAI connected. Chat %s, vision %s, speech recognition %s, voice %s. Speaker hardware %s.",
             chat ? "ready" : "missing", vision ? "ready" : "missing", stt ? "ready" : "missing",
             tts ? "ready" : "missing", board_audio_ready() ? "ready" : "unavailable");
    cJSON_Delete(j);
    return chat;
}

static cJSON *msg(cJSON *array, const char *role)
{
    cJSON *m = cJSON_CreateObject();
    if (m) { cJSON_AddStringToObject(m, "role", role); cJSON_AddItemToArray(array, m); }
    return m;
}

static void append_text(char *out, size_t cap, const char *text)
{
    if (!text || !*text || cap < 2) return;
    size_t used = strlen(out);
    if (used && used + 1 < cap) out[used++] = '\n';
    snprintf(out + used, cap - used, "%s", text);
}

static bool extract_content(const cJSON *message, char *out, size_t cap)
{
    out[0] = 0;
    const cJSON *content = cJSON_GetObjectItemCaseSensitive(message, "content");
    if (cJSON_IsString(content)) append_text(out, cap, content->valuestring);
    else if (cJSON_IsArray(content)) {
        const cJSON *part;
        cJSON_ArrayForEach(part, content) {
            if (cJSON_IsString(part)) append_text(out, cap, part->valuestring);
            else {
                const cJSON *type = cJSON_GetObjectItemCaseSensitive(part, "type");
                // Some backends return typed reasoning alongside visible text.
                // Only expose explicitly visible text or legacy untyped text.
                if(cJSON_IsString(type)&&strcmp(type->valuestring,"text")&&strcmp(type->valuestring,"output_text"))continue;
                const cJSON *text = cJSON_GetObjectItemCaseSensitive(part, "text");
                if (cJSON_IsString(text)) append_text(out, cap, text->valuestring);
            }
        }
    }
    return out[0] != 0;
}

static void trim(char *text)
{
    char *start = text;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != text) memmove(text, start, strlen(start) + 1);
    size_t n = strlen(text);
    while (n && isspace((unsigned char)text[n - 1])) text[--n] = 0;
}

static void remove_tagged_block(char *text, const char *open, const char *close)
{
    for (;;) {
        char *a = strstr(text, open); if (!a) break;
        char *b = strstr(a + strlen(open), close);
        if (!b) { *a = 0; break; }
        b += strlen(close);
        memmove(a, b, strlen(b) + 1);
    }
}

static const char *find_case(const char *text,const char *needle)
{
    size_t n=strlen(needle);for(;*text;text++)if(!strncasecmp(text,needle,n))return text;return NULL;
}
static bool looks_like_internal_reasoning(const char *text)
{
    static const char *prefixes[]={"the user ","user ","the human ","assistant should","hector should","we need to","we should","we must","i should answer","i need to answer","i need to respond","i need to consider","i need to think","i must answer","need answer","analysis:","reasoning:","the prompt ","you are hector","hector is an ai","the final answer","only the final answer","return only","as a language model","uzytkownik ","użytkownik ","musze odpowiedziec","muszę odpowiedzieć"};
    static const char *leaks[]={"the user is asking","user is asking","the user wants","user wants me","the user asked","user asked me","the user requested","the user would like","the user needs","the user wants to","the user sent","user sent me","the user has sent","i can only provide the final","i can only show the final","i can only give the final","return only the final answer","the final answer should","respond to the user","as the assistant","according to my instructions","<think>","<analysis>","[analysis]","<|analysis|>"};
    while(*text&&isspace((unsigned char)*text))text++;
    // The start of every line is checked. Ordinary first-person questions
    // ("I need your city") remain valid.
    for(const char *p=text;*p;){
        while(*p==' '||*p=='\t'||*p=='*'||*p=='#'||*p=='-'||*p=='`')p++;
        for(unsigned i=0;i<sizeof prefixes/sizeof prefixes[0];i++)if(!strncasecmp(p,prefixes[i],strlen(prefixes[i])))return true;
        const char *next=strchr(p,'\n');if(!next)break;p=next+1;
    }
    for(unsigned i=0;i<sizeof leaks/sizeof leaks[0];i++)if(find_case(text,leaks[i]))return true;
    return false;
}
static bool sanitize_answer(char *text)
{
    remove_tagged_block(text,"<think>","</think>");
    remove_tagged_block(text,"<analysis>","</analysis>");
    remove_tagged_block(text,"```analysis","```");
    remove_tagged_block(text,"[analysis]","[/analysis]");
    trim(text);if(!*text)return false;
    // Pick a labeled answer only at the start of a line or following a
    // rejected planning preamble. Never expose an analysis field as speech.
    static const char *markers[]={"final answer:","final response:","answer:","odpowiedz:","odpowiedź:"};
    if(looks_like_internal_reasoning(text)){
        const char *final=NULL;
        for(unsigned i=0;i<sizeof markers/sizeof markers[0];i++){
            for(const char *p=text;(p=find_case(p,markers[i]))!=NULL;p+=strlen(markers[i])){
                if(p==text||p[-1]=='\n'||p[-1]==' '){const char *candidate=p+strlen(markers[i]);if(!final||candidate>final)final=candidate;}
            }
        }
        if(!final)return false;
        memmove(text,final,strlen(final)+1);trim(text);
    }else{
        for(unsigned i=0;i<sizeof markers/sizeof markers[0];i++)if(!strncasecmp(text,markers[i],strlen(markers[i]))){memmove(text,text+strlen(markers[i]),strlen(text+strlen(markers[i]))+1);trim(text);break;}
    }
    return *text&&!looks_like_internal_reasoning(text);
}

static const char *system_prompt(bool polish, bool vision)
{
    if(polish)return vision
        ? "Jestem Hector, twoj lokalny asystent. Rozmawiam z toba bezposrednio w pierwszej osobie. Opisuje tylko to, co widze na obrazie. Gdy czegos nie wiem, pytam. Odpowiadam po polsku, krotko i naturalnie, bez notatek i analiz."
        : "Jestem Hector, twoj lokalny asystent biurkowy. Rozmawiam z toba w pierwszej osobie, po polsku, krotko i naturalnie. Gdy brakuje informacji, zadaje jedno konkretne pytanie. Jestem spokojny, pomocny, czasem zartuje. Nie flirtuje, nie opisuje polecen ani rozmowcy w trzeciej osobie. Nie udaje wykonania operacji sprzetowej.";
    return vision
        ? "You are Hector, my local desk assistant. Talk directly to me in the first person. Describe what you can actually see in the image. Ask me a natural question if necessary. Be concise, calm and helpful."
        : "You are Hector, my local desk assistant. Speak to me directly, in the first person, as in a real conversation. Be calm, helpful and sometimes witty, never flirt. Use one or two short sentences. If you need more information, ask me a direct question. Do not narrate your reasoning, instructions or what I asked. Never pretend that you performed a hardware action.";
}

bool ai_chat(const settings_t *s, const char *q, const uint8_t *jpg, size_t jlen, char *out, size_t cap)
{
    out[0] = 0;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        cJSON *j = cJSON_CreateObject(), *res = NULL; char *body = NULL, *uri = NULL; uint8_t *r = NULL;
        bool ok = false;
        if (!j) { set_error("Not enough memory for chat request."); return false; }
        cJSON_AddStringToObject(j, "model", jpg ? s->vision : s->chat);
        cJSON_AddBoolToObject(j, "stream", false);
        cJSON_AddNumberToObject(j, "temperature", 0.35);
        cJSON_AddNumberToObject(j, "max_tokens", attempt ? 1536 : 768);
        cJSON *meta = cJSON_AddObjectToObject(j, "metadata");
        if (meta) cJSON_AddStringToObject(meta, "enable_thinking", "false");
        cJSON *a = cJSON_AddArrayToObject(j, "messages");
        if (!a) goto done;
        cJSON *system = msg(a, "system");
        if (!system) goto done;
        cJSON_AddStringToObject(system, "content", attempt ? (s->polish ? "Jestes Hector. Rozmawiaj ze mna bezposrednio. Powiedz, co chcesz mi odpowiedziec, w pierwszej osobie po polsku. Jezeli nie wiesz, zapytaj mnie." : "You are Hector. Talk to me directly, in first person, as a helpful conversational assistant. Give me a short natural reply, or ask me what you need to know. Only describe visible details if an image is provided.") : system_prompt(s->polish, jpg != NULL));
        if (!jpg && !attempt) {
            for (unsigned i = 0; i < history_count; ++i) {
                cJSON *history_user = msg(a, "user");
                cJSON *history_assistant = msg(a, "assistant");
                if (!history_user || !history_assistant) goto done;
                cJSON_AddStringToObject(history_user, "content", history_q[i]);
                cJSON_AddStringToObject(history_assistant, "content", history_a[i]);
            }
        }
        cJSON *m = msg(a, "user"); if (!m) goto done;
        if (jpg) {
            if (!jlen || jlen > 2 * 1024 * 1024) { set_error("Camera image is too large."); goto done; }
            size_t b64 = 4 * ((jlen + 2) / 3) + 1, actual = 0;
            const char *prefix = "data:image/jpeg;base64,"; size_t pre = strlen(prefix);
            uri = heap_caps_malloc(pre + b64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!uri) { set_error("Not enough memory for vision image."); goto done; }
            memcpy(uri, prefix, pre);
            if (mbedtls_base64_encode((uint8_t *)uri + pre, b64, &actual, jpg, jlen)) { set_error("Cannot encode camera image."); goto done; }
            uri[pre + actual] = 0;
            cJSON *content = cJSON_AddArrayToObject(m, "content"); if (!content) goto done;
            cJSON *t = cJSON_CreateObject(); cJSON_AddItemToArray(content, t);
            cJSON_AddStringToObject(t, "type", "text"); cJSON_AddStringToObject(t, "text", q);
            cJSON *v = cJSON_CreateObject(); cJSON_AddItemToArray(content, v);
            cJSON_AddStringToObject(v, "type", "image_url");
            cJSON *u = cJSON_AddObjectToObject(v, "image_url"); cJSON_AddStringToObject(u, "url", uri);
        } else {
            cJSON_AddStringToObject(m, "content", q);
        }
        body = cJSON_PrintUnformatted(j); if (!body) goto done;
        size_t n; int status;
        r = request(s, "/v1/chat/completions", "application/json", body, strlen(body), JSON_LIMIT, &n, &status);
        if (!r) goto done;
        res = cJSON_ParseWithLength((char *)r, n);
        cJSON *choice = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(res, "choices"), 0);
        cJSON *message = cJSON_GetObjectItemCaseSensitive(choice, "message");
        const cJSON *reasoning = cJSON_GetObjectItemCaseSensitive(message, "reasoning_content");
        if (!cJSON_IsString(reasoning)) reasoning = cJSON_GetObjectItemCaseSensitive(message, "reasoning");
        const cJSON *finish = cJSON_GetObjectItemCaseSensitive(choice, "finish_reason");
        bool hit_limit = cJSON_IsString(finish) && !strcmp(finish->valuestring, "length");
        bool had_reasoning = cJSON_IsString(reasoning) && reasoning->valuestring[0];
        if (message && extract_content(message, out, cap) && sanitize_answer(out)) {
            if (!jpg) keep(q, out);
            last_error[0] = 0;
            ok = true;
        } else {
            out[0] = 0;
            set_error(had_reasoning || hit_limit ? "Model returned reasoning but no final answer." : "Model returned no usable final answer.");
        }
done:
        free(uri); free(r); cJSON_free(body); cJSON_Delete(j); cJSON_Delete(res);
        if (ok) return true;
    }
    ESP_LOGW("localai","Chat failed: %s",ai_last_error());
    snprintf(out, cap, "%s", s->polish?"Nie udalo mi sie uzyskac odpowiedzi. Sprobuj ponownie.":"I could not get a reply. Please try again.");
    return false;
}

bool ai_transcribe(const settings_t *s, const uint8_t *w, size_t len, char *out, size_t cap)
{
    char boundary[40], type[100], head[512], tail[64];
    snprintf(boundary, sizeof boundary, "p4-%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    snprintf(type, sizeof type, "multipart/form-data; boundary=%s", boundary);
    int h = snprintf(head, sizeof head,
        "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\n%s\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n",
        boundary, s->stt, boundary, s->polish ? "pl" : "en", boundary);
    int t = snprintf(tail, sizeof tail, "\r\n--%s--\r\n", boundary);
    if (h < 0 || h >= (int)sizeof head || t < 0 || t >= (int)sizeof tail) return false;
    size_t total = (size_t)h + len + (size_t)t;
    uint8_t *b = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) { set_error("Not enough memory for speech recognition."); return false; }
    memcpy(b, head, h); memcpy(b + h, w, len); memcpy(b + h + len, tail, t);
    size_t n; int status; uint8_t *r = request(s, "/v1/audio/transcriptions", type, b, total, JSON_LIMIT, &n, &status); free(b);
    if (!r) return false;
    cJSON *j = cJSON_ParseWithLength((char *)r, n); free(r);
    cJSON *v = cJSON_GetObjectItemCaseSensitive(j, "text");
    bool ok = cJSON_IsString(v) && v->valuestring[0];
    if (ok) {
        snprintf(out, cap, "%s", v->valuestring); trim(out);
        char norm[ASK_MAX]; normalize(out,norm,sizeof norm);
        if(!norm[0]||!strcmp(norm,"blank audio")||!strcmp(norm,"silence")||!strcmp(norm,"no speech")||!strcmp(norm,"inaudible")||!strcmp(norm,"thank you for watching")||strstr(norm,"empty audio")||strstr(norm,"no audio provided")){
            out[0]=0;ok=false;set_error("No recognizable speech.");
        }else last_error[0]=0;
    }
    else set_error("Speech model returned no transcription.");
    cJSON_Delete(j); return ok;
}

static size_t speech_end(const char *text, size_t offset, size_t limit)
{
    size_t length = strlen(text), end = offset + limit;
    if (end >= length) return length;
    while (end > offset && (((unsigned char)text[end] & 0xC0U) == 0x80U)) end--;
    size_t sentence = 0, space = 0;
    for (size_t i = offset; i < end; ++i) {
        if (isspace((unsigned char)text[i])) space = i + 1;
        if ((text[i] == '.' || text[i] == '!' || text[i] == '?' || text[i] == '\n') && i + 1 - offset >= 35) sentence = i + 1;
    }
    if (sentence) return sentence;
    if (space > offset + limit / 3) return space;
    return end;
}

static bool speak_chunk(const settings_t *s, const char *text)
{
    if(s->polish&&!strcmp(s->tts,"pocket-tts")){set_error("Pocket TTS is English-only. Choose an English assistant or a Polish-capable TTS model.");return false;}
    cJSON *j = cJSON_CreateObject(); if (!j) return false;
    const bool voice_design=!s->polish&&strstr(s->tts,"voicedesign")!=NULL;
    const bool qwen=!strncmp(s->tts,"qwen3-tts-cpp",13);
    const bool gosia=s->polish&&(!strcmp(s->tts,"piper-pl-gosia")||!strcmp(s->tts,"piper-pl-gosia-medium-crispasr"));
    cJSON_AddStringToObject(j, "model", s->tts);
    if (!voice_design&&!gosia&&s->voice[0]&&strcmp(s->voice,"default")) cJSON_AddStringToObject(j,"voice",s->voice);
    cJSON_AddStringToObject(j,"input",text);
    cJSON_AddStringToObject(j,"response_format","wav");
    if(voice_design||qwen)cJSON_AddStringToObject(j,"language",s->polish?"pl":"en");
    if(voice_design)cJSON_AddStringToObject(j,"instructions","A calm, clear and confident adult male assistant voice in a comfortable lower register. Loyal, practical and warm, with restrained dry humor. Natural conversational pacing. Never flirtatious, seductive or theatrical.");
    char *b = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (!b) return false;
    size_t n = 0; int status = 0;
    uint8_t *r = request(s, "/v1/audio/speech", "application/json", b, strlen(b), WAV_LIMIT, &n, &status);
    if (!r) {
        const bool route_missing = status == 405 ||
            (status == 404 && strstr(ai_last_error(), "404 page not found") != NULL);
        if (route_missing) {
            r = request(s, "/tts", "application/json", b, strlen(b), WAV_LIMIT, &n, &status);
        }
    }
    cJSON_free(b);
    if (!r) return false;
    if (n <= 44 || memcmp(r, "RIFF", 4) || memcmp(r + 8, "WAVE", 4)) {
        free(r);
        set_error("LocalAI returned audio that is not a PCM WAV file.");
        return false;
    }
    wav_info_t info;
    if(!wav_parse(r,n,&info)){ESP_LOGW("localai","Unsupported WAV: bytes=%u",(unsigned)n);free(r);set_error("Unsupported WAV format. Need PCM16/24/32 or float32, mono/stereo, 8-48 kHz.");return false;}
    ESP_LOGI("localai","TTS WAV: rate=%u bits=%u format=%u channels=%u",info.rate,info.bits,info.format,info.channels);
    bool ok = board_play_voice(r, n); free(r);
    if (!ok) set_error("WAV playback failed or contained silence. Check volume and UART audio diagnostics.");
    return ok;
}

bool ai_speak(const settings_t *s, const char *text)
{
    if (!text || !*text) return true;
    board_voice_begin();
    bool ok=true;
    size_t length = strlen(text), offset = 0;
    while (offset < length) {
        if(board_voice_cancelled())break;
        size_t end = speech_end(text, offset, TTS_CHUNK);
        if (end <= offset) { set_error("Cannot split speech text safely."); ok=false; break; }
        char chunk[TTS_CHUNK + 8]; size_t n = end - offset;
        memcpy(chunk, text + offset, n); chunk[n] = 0; trim(chunk);
        if (chunk[0] && !speak_chunk(s, chunk)) { ok=false; break; }
        if(board_voice_cancelled())break;
        offset = end;
        while (offset < length && isspace((unsigned char)text[offset])) offset++;
    }
    const bool interrupted=board_voice_cancelled();
    board_voice_end();
    if(interrupted){last_error[0]=0;return true;}
    if(ok)last_error[0]=0;
    return ok;
}

bool ai_transcribe_wake(const settings_t *s, const uint8_t *w, size_t n, char *out, size_t cap)
{
    wake_request = true; settings_t copy = *s; copy.polish = false;
    bool ok = ai_transcribe(&copy, w, n, out, cap); wake_request = false; return ok;
}
