/* Track O (options), first set: config\graphics.ini. See gfx_options.c and plan\phases\O1_options.md. */
#ifndef GFX_OPTIONS_H
#define GFX_OPTIONS_H
typedef struct {
    char path[260];
    int renderer;            /* 0 Vulkan (default), 1 OpenGL                               env SB_RENDERER=vk|gl wins */
    int window_mode;         /* 0 windowed, 1 borderless (desktop size), 2 fullscreen (borderless, topmost, covering the monitor) */
    int width, height;       /* client size of the windowed mode */
    int present;             /* 0 clock (mailbox, else immediate, paced by our 60 Hz clock), 1 vsync on (fifo), 2 vsync off (immediate), 3 mailbox;   env SB_VK_PRESENT wins */
    char gpu[64];            /* "" = discrete first; an index of the printed list, or a part of the device name   env SB_VK_DEVICE wins */
    float scale;             /* internal resolution scale asked for (Vulkan: nvn_vk_draw.c rs_scale, 0.25 .. 2.0 since PR #8 (stephenjayakar); env SB_VK_SCALE wins) */
    int handheld;            /* 1: the game is told it runs handheld = it makes its own 1280x720 render targets instead of 1920x1080 */
    int aniso;               /* 0 = the game's own value; 2, 4, 8, 16 = at least that on samplers that filter between mip levels */
    int overlay;             /* 1: frame time in the title bar and a "frame-time:" log line every second */
    int shader_skip;         /* shader_wait: 0 hold (a draw waits for its shader or pipeline: the frame is late), 1 skip (near a fight the draw is left out until they are ready; nvn_vk_m4.c skip_on; env SB_VK_NOHOLD wins) */
    int bc7_textures;       /* #54: 1 (default) = textures from `sbbuild textures`' pack where it has them (nvn_gl.c pack_on); env SB_BC7_TEXTURES wins */
    int profile;            /* 0 custom (the keys as written), 1 low: scale, aniso and present are set by the profile (gfx_options.c) */
    int shader_prepare;     /* track V session 14 (appended: older objects keep their offsets): 0 first_run (the game is held at its first frame until every shader of the game's data is prepared, once per GPU + driver), 1 background (as before), 2 off;  env SB_VK_PREPARE wins */
    int aspect_stretch;     /* [Recomps#1] aspect = keep (0, default: the picture keeps its shape, black bars on a wider or taller
                               window, e.g. an ultrawide monitor) | stretch (1: it fills the window); nvn_vk_draw.c present (Vulkan) */
    int frame_rate;         /* [Recomps#1] frame_rate = 60 .. 960 (arbitrary integer): above 60 the game's clock measures real time and display.c paces at this rate; env SB_FRAME_RATE wins */
    int hdr;                /* [Recomps#1] hdr = auto (0: HDR output while Windows HDR is on for the window's monitor) | off (1) | on (2: always);
                               nvn_vk_draw.c hdr_* (Vulkan on Windows; finding 147) */
    int hdr_scrgb;          /* [Recomps#1] hdr_format = hdr10 (0: 10-bit PQ, BT.2020) | scrgb (1: 16-bit floating point, linear) */
    float hdr_paper_white;  /* [Recomps#1] hdr_paper_white: the game's white in nits (80 .. 1000); 0 = auto: Windows' SDR content brightness */
    int hdr_srgb;           /* [Recomps#1] hdr_gamma = 2.2 (0: the game's values read as an SDR monitor shows them) | srgb (1: as Windows shows SDR apps) */
    int cutscene_fps;       /* [storybook] cutscene_fps = 30 (the game's 30 fps mode on the title, in menus and cutscenes, as on the console) | 60;
                             * env SB_CUTSCENE_FPS wins; read by game_shim_eh.c h_fps_mode_set through that variable */
    float texture_lod_bias; /* [storybook] the mip bias, -1 (0 = the game's own; no key since 2026-11-10); added to every sampler that uses
                             * mip maps (nvn_vk_draw.c sampler_get); env SB_TEXTURE_LOD_BIAS wins */
    int model_lod_high;     /* [storybook] model_lod = game (0) | highest (1); game_shim_eh.c h_model_lod through SB_MODEL_LOD */
    int no_film_grain;      /* [storybook] film_grain = on (the game's own) | off; nvn_vk_m4.c stage_fx */
    float aspect_ratio;     /* [storybook] aspect_ratio = 16:9 (0: the game's own) | auto (-1: the monitor's shape, gfx_aspect_window) | <w>:<h>: the shape of the game's screen, at the next start; handed on as
                             * RECOMPS_ASPECT (game_shim_eh.c, r2_imports.c, nvn_vk_draw.c rs_xstretch/rs_ystretch), which wins when set */
    int hud_centre;         /* [storybook] hud_area = screen (0: at non-16:9 aspects the HUD's corners go to the screen's edges) | 16:9 (1: kept in the middle);
                             * handed on as RECOMPS_HUD_CENTRE=1 */
    int upscaler;           /* [storybook] issue 118: upscaler = off (0) | fsr3 (1: FSR 3.1 as anti-aliasing, nvn_vk_fsr.c) | fsr3_quality (2) | fsr3_balanced (3)
                               | fsr3_performance (4) | fsr3_ultra_performance (5): FSR 3.1 upscaling to the internal resolution
                               | dlaa (6) | dlss_quality (7) | dlss_balanced (8) | dlss_performance (9) | dlss_ultra_performance (10): DLSS (nvn_vk_dlss.c)
                               | fsr4 (11) | fsr4_quality (12) | fsr4_balanced (13) | fsr4_performance (14) | fsr4_ultra_performance (15): FSR 4 (nvn_vk_fsr4.c)
                               | xess (16) | xess_quality (17) | xess_balanced (18) | xess_performance (19) | xess_ultra_performance (20): XeSS (nvn_vk_xess.c),
                               each in the place of the FSR 3.1 mode of the same rank, which runs where it cannot; env SB_UPSCALER wins */
    float hdr_peak;         /* [storybook] hdr_peak: the scene's brightest parts in nits with HDR on (80 .. 10000); 0 = auto (nvn_vk_draw.c hdr_var) */
    int surround;           /* [storybook] audio_output = stereo (0) | surround (1: the game's own 5.1 mix goes to the device, nnaudio.c); at the next start; env SB_AUDIO_CHANNELS wins */
    float volume;           /* [storybook] volume = 0 .. 200 in the file, 0 .. 2 here (1 = the game's own level; above it loud passages can clip); live (nnaudio.c convert) */
} GfxOptions;
const GfxOptions *gfx_options(void);      /* any thread; read once (the file is written with defaults when it does not exist) */
int gfx_pace_rate(void);                  /* [Recomps#1] the rate display.c paces the game at: 60, or frame_rate above 60 (SB_PACE_120=0: 60 and the lifted limiter) */
int gfx_ini_refresh(const char *path);                   /* [storybook] a new version's comments and keys in the player's file, values kept; 1 = rewritten */
void gfx_aspect_window(int w, int h);     /* [storybook] aspect_ratio = auto: the monitor's size, before the game starts (display.c) */
void gfx_window_size(int mw, int mh, int *w, int *h);      /* [storybook] the windowed client size: the picture's shape, inside the screen's free area mw x mh */
int gfx_ini_get(const char *key, char *out, size_t n);      /* [storybook] graphics.ini's value of a key as the reader sees it; 0 = not in the file */
int gfx_option_set(const char *key, const char *val);     /* [storybook] rewrite the key in graphics.ini (comments and other keys kept), take over the live keys; 0 = not written */
#endif
