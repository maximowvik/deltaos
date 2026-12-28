/* programs/meteorit-shell-sound/main.c — параллельный клиент звуков shell.
 * Запускается meteorit-shell рядом с графическим циклом, читает тему аудио
 * и воспроизводит событие shell_startup/startup, не блокируя отрисовку. */
#include "libdelta.h"
#include "meteorit_audio.h"

static char *ss_put(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *ss_uint(char *p, uint32_t v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

int delta_main(unsigned drive)
{
    char path[224], theme[64], line[256];
    char *p;
    meteorit_audio_sound_t snd;
    int16_t *pcm;
    uint32_t got = 0u;
    const char *event = "shell_startup";
    (void)drive;

    (void)delta_set_process_name("meteorit-shell-sound.elf");
    theme[0] = '\0';
    (void)meteorit_audio_theme_name(theme, (uint32_t)sizeof(theme));
    if (!meteorit_audio_theme_event_path("shell_startup", path,
                                         (uint32_t)sizeof(path))) {
        event = "startup";
        if (!meteorit_audio_theme_event_path("startup", path,
                                             (uint32_t)sizeof(path))) {
            delta_serial_print("METEORIT-SHELL-SOUND: missing event shell_startup\n");
            return 1;
        }
    }
    if (!meteorit_audio_decode_file(path, &snd)) {
        delta_serial_print("METEORIT-SHELL-SOUND: decode failed path=");
        delta_serial_print(path);
        delta_serial_print("\n");
        return 1;
    }
    pcm = (int16_t *)delta_alloc(48000u * 4u);
    if (pcm) {
        got = meteorit_audio_render_s16(&snd, 48000u, pcm, 48000u);
        delta_free(pcm);
    }
    p = line;
    p = ss_put(p, "METEORIT-SHELL-SOUND: play theme=");
    p = ss_put(p, theme[0] ? theme : METEORIT_AUDIO_THEME_DEFAULT);
    p = ss_put(p, " event=");
    p = ss_put(p, event);
    p = ss_put(p, " path=");
    p = ss_put(p, path);
    p = ss_put(p, " frames=");
    p = ss_uint(p, got);
    p = ss_put(p, " rate=48000 s16stereo\n");
    *p = '\0';
    delta_serial_print(line);
    meteorit_audio_free(&snd);
    return got ? 0 : 1;
}
