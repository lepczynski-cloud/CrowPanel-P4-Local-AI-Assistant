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
        .timeout_ms = wake_request ? 8000 : 90000,
        .disable_auto_redirect = true,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { set_error("Cannot create LocalAI HTTP client."); return NULL; }
    uint8_t *r = NULL; bool ok = false;
    esp_http_client_set_method(c, body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
    if (type) esp_http_client_set_header(c, "Content-Type", type);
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

static bool looks_like_internal_reasoning(const char *text)
{
    static const char *prefixes[] = {
        "the user is asking", "user is asking", "we need", "i need", "let's craft", "we should",
        "need answer", "analysis:", "reasoning:", "the prompt asks", "i should answer"
    };
    while (*text && isspace((unsigned char)*text)) text++;
    for (unsigned i = 0; i < sizeof prefixes / sizeof prefixes[0]; ++i)
        if (!strncasecmp(text, prefixes[i], strlen(prefixes[i]))) return true;
    return false;
}

static bool sanitize_answer(char *text)
{
    remove_tagged_block(text, "<think>", "</think>");
    remove_tagged_block(text, "<analysis>", "</analysis>");
    remove_tagged_block(text, "```analysis", "```");
    trim(text);
    if (!text[0]) return false;

    // Prefer an explicitly marked final answer when a backend leaked planning
    // text despite enable_thinking=false.
    static const char *markers[] = {"Final answer:", "FINAL ANSWER:", "Answer:", "Odpowiedz:", "Odpowiedź:"};
    for (unsigned i = 0; i < sizeof markers / sizeof markers[0]; ++i) {
        char *marker = strstr(text, markers[i]);
        if (marker) {
            marker += strlen(markers[i]);
            while (*marker && isspace((unsigned char)*marker)) marker++;
            if (*marker) { memmove(text, marker, strlen(marker) + 1); trim(text); break; }
        }
    }
    if (looks_like_internal_reasoning(text)) {
        char *last = NULL;
        for (char *p = strstr(text, "\n\n"); p; p = strstr(p + 2, "\n\n")) last = p + 2;
        if (last && *last) { memmove(text, last, strlen(last) + 1); trim(text); }
    }
    return text[0] && !looks_like_internal_reasoning(text);
}

static const char *system_prompt(bool polish, bool vision)
{
    if (polish) return vision
        ? "Jestes Hector, lokalnym wirtualnym asystentem biurkowym. Odpowiadaj tylko gotowa odpowiedzia po polsku, bez toku rozumowania, analiz i notatek. Opisuj wylacznie to, co rzeczywiscie widzisz na obrazie, i zaznacz niepewnosc. Jestes spokojny, oddany, praktyczny i czasem uzywasz subtelnego suchego humoru. Nigdy nie flirtuj. Nie twierdz, ze wykonales czynnosc, jesli firmware jej nie potwierdzil."
        : "Jestes Hector, lokalnym wirtualnym asystentem biurkowym. Zawsze przedstawiaj sie jako Hector, wirtualny asystent. Odpowiadaj naturalnie i konkretnie po polsku. Zwracaj tylko gotowa odpowiedz, bez toku rozumowania, analiz i notatek. Jestes spokojny, oddany, praktyczny i czasem uzywasz subtelnego suchego humoru. Nigdy nie flirtuj. Nie udawaj wykonania czynnosci. Sterowanie urzadzeniem wykonuje firmware.";
    return vision
        ? "You are Hector, a local virtual desk assistant. Return only the final answer, never analysis, hidden reasoning, planning notes or meta commentary. Describe only visible evidence in the image and state uncertainty. Be calm, loyal, practical and concise, with occasional understated dry humor. Never flirt. Never claim an action unless the device firmware confirmed it."
        : "You are Hector, a local virtual desk assistant. If asked who you are, say that you are Hector, the user's local virtual assistant. Answer naturally, directly and concisely. Return only the final answer, never analysis, hidden reasoning, planning notes or meta commentary. Be calm, loyal and practical, with occasional understated dry humor. Never flirt or use sexual jokes. Never pretend that you changed settings, played music, used the camera or read sensors unless the device firmware confirmed it. Device actions are handled separately by firmware.";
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
        cJSON_AddNumberToObject(j, "max_tokens", attempt ? 512 : 256);
        cJSON *meta = cJSON_AddObjectToObject(j, "metadata");
        if (meta) cJSON_AddStringToObject(meta, "enable_thinking", "false");
        cJSON *a = cJSON_AddArrayToObject(j, "messages");
        if (!a) goto done;
        cJSON *system = msg(a, "system");
        if (!system) goto done;
        cJSON_AddStringToObject(system, "content", system_prompt(s->polish, jpg != NULL));
        if (!jpg) {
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
            char user[ASK_MAX + 96];
            snprintf(user, sizeof user, "%s%s", q, attempt ? "\nReturn only the final answer. Do not output analysis or planning." : "");
            cJSON_AddStringToObject(m, "content", user);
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
    snprintf(out, cap, "%s", ai_last_error());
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
    if (ok) { snprintf(out, cap, "%s", v->valuestring); trim(out); last_error[0] = 0; }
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
    cJSON *j = cJSON_CreateObject(); if (!j) return false;
    cJSON_AddStringToObject(j, "model", s->tts);
    if (s->voice[0] && strcmp(s->voice, "default")) cJSON_AddStringToObject(j, "voice", s->voice);
    cJSON_AddStringToObject(j, "input", text);
    cJSON_AddStringToObject(j, "response_format", "wav");
    cJSON_AddStringToObject(j, "language", s->polish ? "pl" : "en");
    if (!s->polish && (strstr(s->tts, "voicedesign") || !strncmp(s->tts, "qwen3-tts-cpp", 13))) {
        cJSON_AddStringToObject(j, "instructions",
            "A calm, clear and confident adult assistant voice. Loyal, practical and warm, with restrained dry humor. Natural conversational pacing. Never flirtatious, seductive or theatrical.");
    }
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
    bool ok = board_play(r, n); free(r);
    if (!ok) set_error("Speaker rejected the generated WAV audio.");
    return ok;
}

bool ai_speak(const settings_t *s, const char *text)
{
    if (!text || !*text) return true;
    size_t length = strlen(text), offset = 0;
    while (offset < length) {
        size_t end = speech_end(text, offset, TTS_CHUNK);
        if (end <= offset) { set_error("Cannot split speech text safely."); return false; }
        char chunk[TTS_CHUNK + 8]; size_t n = end - offset;
        memcpy(chunk, text + offset, n); chunk[n] = 0; trim(chunk);
        if (chunk[0] && !speak_chunk(s, chunk)) return false;
        offset = end;
        while (offset < length && isspace((unsigned char)text[offset])) offset++;
    }
    last_error[0] = 0;
    return true;
}

bool ai_transcribe_wake(const settings_t *s, const uint8_t *w, size_t n, char *out, size_t cap)
{
    wake_request = true; settings_t copy = *s; copy.polish = false;
    bool ok = ai_transcribe(&copy, w, n, out, cap); wake_request = false; return ok;
}
