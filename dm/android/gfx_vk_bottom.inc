// ---------------- The lower screen's HUD (Warp Star Native, 12-12) ----------------
// A device with a second screen (the AYN Thor's lower one) shows pieces of the game's own HUD there: chosen draws of the game are drawn a second time into an image of
// the lower screen's size, their viewport and scissor mapped so that a rectangle of the game's picture fills a rectangle of the lower screen. What is drawn there is
// the game's own draw (its shaders, its textures, its vertices), at the lower screen's resolution, not a crop of the finished picture scaled up. A "move" rule leaves the
// draw out of the upper picture, so that HUD piece is on the lower screen alone.
// Nothing runs unless the front end has a lower screen to show it on (vkb_bot_live) and env.txt gives rules, screens or art:
//   DM_BOT_RULES=<rule>;<rule>;...   a rule: [screen/]group,mode,fs,vs,tw,th,pw,ph[,pf[,t1w,t1h]]   (up to 224 rules (12-22: from 160), groups 0..191 (12-22: from 96; keys 0..63 only); 12-14: from 96, its last rule was being dropped)
//       mode p (pieces, 12-13: rider select laid out for the lower screen): group a-b[@t]: drawn below once per group a..b, each its rectangle (cut by its scissor),
//       and above only as group t's zoom (its rectangle moved, the rest cut away; no @t: not above; @t-u: once per group t..u). Mode z takes a range a-b the same way:
//       the draw made above once per group, each its own rectangle moved (12-13: the rider and machine lists' panels and stats spread over the upper screen). A screen named name+ keeps its rules under a screen of higher priority
//       drawn over it (its signature seen this frame or the last), for the draws before that screen's signature
//       mode m (move: drawn below only) or c (copy: drawn in both) or z (zoom: drawn above only, the group mapping a rectangle of the picture onto another of it, bot_zoom) or n (none: left as it is, the rules after it not asked) or h (hide: left out above, drawn nowhere: the main menu's preview video over its card, the video being
//       below as art), or a / b: moved only while the swap (a tap on the lower screen, front_bot.inc n_bottom_tap) is
//       off / on, else left above (the map and the speedometer take turns below); fs / vs the fragment / vertex shader key's first hex digits or *, tw x th the fragment
//       stage's first texture (0 = any), pw x ph the pass's target (0 = any), pf its Vulkan format (0 = any: the game's 1920x1080 masks are vk37, its HUD vk43),
//       t1w x t1h the fragment stage's second texture (a masked piece: its first texture is the 1920x1080 mask, its own picture the second). The first rule that matches takes it.
//       screen/: the rule belongs to that screen (DM_BOT_SCREEN): it applies only while the screen is the current one and, unless the mode has a ~ after it (m~: "held"),
//       only to draws after the screen's own signature in the same frame (so a screen's rules never take the draws of the screen before or after it). Screen rules
//       apply in any scene (the scene gate is for the others).
//       A digit after the mode (p~3, 12-22: the loading screen's riders, never cut in two): only while DM_BOT_COUNT=<fs>,<tw>,<th>'s draw was made that many times in the last frame
//       A k after mode n or z (n~k, z~k, 12-22: City Trial's last lobby and the loading screens, whose background the game paints on a layer of its own first): the draw puts a layer on
//       the picture, its first texture: left as it is (z: zoomed), and all that is drawn on that layer left as it is (so too for a layer put on that one) (known from the last 3 frames)
//   DM_BOT_SCREEN<n>=name:alt|alt...[^zoom][>start][/end|end...]  (start = fs,tw,th: the rules not held begin at its first draw after the signature, 12-13; zoom = fs,tw,th: its rules with a ^ after the mode, z^, begin at its first draw in a frame) n 0..47 is the priority (0 first; 12-22: from 32); alt = fs,tw,th[@pw,ph][+t1w,t1h]: a draw (+: its second texture's size too, 12-22: a masked piece) of that fragment shader and first texture size (into a target
//                                    of that size). A screen is up in a frame where one of its alternatives was drawn; the current screen is the first one up
//                                    (promoted at once mid-frame, demoted at the frame's end). Logged: . end = fs,tw,th: the screen's rules
//                                    stop at the first such draw after its signature in a frame (a footer drawn with the same shaders stays above)
//   DM_BOT_ART<n>=screen:fs,src,w,h[,light[,x,y,w,h]]   (n 0..31, 12-14: from 23; screen * = any) the lower screen's background while that screen is current: the image src of a draw of
//                                    fragment shader fs (0 / 1: its first / second texture, T: the pass's own target, read at the end of the frame), w x h its size,
//                                    cropped to x,y,w,h (its pixels, top left as shown; default all of it), covering the screen, at light percent (default 100).
//   DM_BOT_ART<n>=screen:picture,x,y,w,h[,light[,level]]   (level 7, 12-14: that rectangle sharp, its shape kept, against the lower screen's bottom left, over the same blurred)
//   DM_BOT_HOLD_KEEP=screen|screen   while one of these screens is up, the other screens' held pictures (DM_BOT_HOLD) are kept for the way back (12-14: the main menu's ZL board)
//   DM_BOT_ART<n>=screen:picture,x,y,w,h[,light[,level]]  that rectangle of the upper picture (its pixels, top left as shown), stretched over the lower screen, blurred
//                                    (level 0..6: halved 1..7 times, default 2; 6, 15x9, only its colours: a race's colour wash) at light percent: the scene going on below the upper screen
//   DM_BOT_ART<n>=screen:#rrggbb     a plain colour instead. The first entry whose draw was seen and whose screen is current wins (front_bot.inc holds the last one a while)
//   DM_BOT_G<n>=x,y,w,h:X,Y,W,H      the game picture's rectangle (pixels of its target, from the top left as shown) and where it goes on the lower screen (its pixels)
//   DM_BOT_BG=rrggbb                 the lower screen's colour when no art is shown (front_bot.inc; default 000000: the OLED's black)
//   DM_BOT_ANCHOR=<group>,...       the lower screen shows a frame's pieces only if one of these groups was drawn in it (the map, the speedometer): a results screen
//                                    the game draws over its HUD (Road Trip's victory screen still draws the boost gauge) stays empty. None given: every frame.
//                                    Keyed groups and groups of screen rules count as anchors
//   DM_BOT_LOG=1                     a line every 300 presents: draws taken per rule
//   M, C, A, B: m, c, a, b with mode r's box check (the minimap's shader also draws menus' boxes in the same scene)
//   mode r: moved, but only a draw whose vertices' box has its centre inside the group's rectangle of the game picture. The box: attribute 0's x, y (32-bit floats)
//       of the vertices the draw's indices name, put in pixels from the top left by DM_BOT_VXF=sx,ox,sy,oy (default 1,960,-1,540). Kirby Air Riders' UI shader
//       pulls its vertices from storage buffers: its records read instead (bot_ubox, 12-23)
//   DM_BOT_KEY<n>=fs,tw,th[|fs,tw,th[|fs,tw,th]]   group n's rules are on only while a draw of one of those (fragment shader, first texture size) was made in this or the
//                                    last DM_BOT_KEY_HOLD<n> (else DM_BOT_KEY_HOLD, default 2) frames (a panel's own piece), in any scene (the scene gate is for the other
//                                    groups); a group with a key counts as an anchor. A key should not be a piece the group's own rules move (it would turn itself on anywhere)
// The images: three, in turn; the one drawn into during a frame is handed to the front end with that frame (vkb_frame.bot), cleared before its first draw to
// (0,0,0,1): the game's HUD keeps transmittance in alpha (its pieces blend alpha with ZERO, ONE_MINUS_SRC_ALPHA), so the front end puts it over the background
// with ONE, SRC_ALPHA (front_bot.inc bc_up)
enum { BOT_NR = 420, BOT_NG = 224, BOT_NS = 56, BOT_NA = 32, BOT_NALT = 6, BOT_NP = 8 };
// DM_BOT_POKE<n>=screen:fs,slot,byte,value      while that screen is on, a read-only storage buffer of that fragment shader (its slot: res.json sbufs "slot") is bound as a private copy
//                                    with the float at that byte set to value (the game's memory and other draws untouched). value ?: nothing changed, the buffer's first
//                                    96 words logged whenever they change (DM_BOT_POKE_LOGS lines at most, default 300), to find what to change; each buffer address
//                                    keeps its own last value (up to 4 a poke: with one, two buffers taken in turn were logged every frame)
// DM_BOT_HOVER<n>=fs,hash,x,y,w,h   (n 0..23; 12-13, the user: in a mode's own menu, ) the option a mode's menu
//                                    hovers, known by the game's text it draws for it (its description): a draw of fragment shader fs whose vertex shader's first
//                                    storage buffer of slot DM_BOT_HOVER_SLOT (default 0) hashes (FNV-1a 64, its bytes, 64 KB at most) to hash; x,y,w,h: that option's name in the upper picture
//                                    (as a 1920x1080 upper screen shows it, top left; scaled to the picture), shown in the gap the mode's name leaves in its band (DM_BOT_BANDNAME, front_bot.inc). The last one
//                                    DM_BOT_HOVER_WORDS=stride,w,w...: only those words (up to 8) of each stride-byte record hashed (Kirby Air Riders' glyphs: 224,20,25,
//                                    each glyph's size in the font atlas: its place there changes from session to session, its position and colour animate). The last one
//                                    matched stays until another is (reset in the main menu). DM_BOT_HOVER_LOG=fs: each new hash of that shader's draws logged, to find them
// DM_BOT_HOLD<n>=screen:group,x,y,w,h,fs   (n 0..3) a picture the game shows a moment, held: in a pass where a draw of a rule of that group (mode h) was left out while
//                                    the screen is current, the draws after it into the same target with that fragment shader are a card (the last one's first texture
//                                    larger than 1x1 its identity: the icon). On the card's first frame (a new icon, or none in the 4 frames before) the target's
//                                    rectangle x,y,w,h (its texels, row 0 first, as a pass dump shows them) is copied into an image of its own; from then on, once the
//                                    game is done with that target and before anything reads it, the picture is copied back there every frame, so the card stays solid
//                                    where the game fades it, and the hidden draw's place shows it instead. Dropped when the screen changes. The main menu's mode card,
//                                    held on the upper screen's desk panel (12-12), its preview video hidden there (it plays below as art).
//                                    Logged: 
// DM_BOT_BANDS<n>=screen:hold,fs,w,h,x,y,w,h[,card[,caption[,flip]]]   (n 0..3) while that screen is current and its art is fitted (DM_BOT_ART mirror 2), the bands
//                                    above and below the art are the held card's instead of the art's blur (12-13): the whole background filled with the colour at the
//                                    card's corner (uv 0.02,0.02: its fill, the icon being centred; sampled on the GPU, no read back), the card (DM_BOT_HOLD<hold>'s
//                                    picture) drawn whole in the top band (card percent of the band's height, default 85, its shape kept, centred), and the game's
//                                    caption in the bottom band: the texture w x h of a draw of fragment shader fs (the first 2D one of that size it samples), its
//                                    rectangle x,y,w,h (texels, row 0 first, as a pass dump shows them), its alpha the transmittance (0 the text), drawn white by
//                                    its coverage (1 - alpha) at most caption percent of the band's height (default 45) and the screen's width, centred. flip: both
//                                    stored bottom up (default -1: as the game's render targets are, NVN's lower-left origin; 0 / 1 to force). No card held yet, or
//                                    no such draw in the last 4 frames: the blur, as before. The main menu: the mode's colour and icon above its preview video, the
//                                    mode's line below it (the desk's draw aee3da16 samples the panel overlay, a 2048x1024 the game draws each frame, at binding 13)
//                                    The caption is copied at the present of each frame that drew it, in the replay's own stream, into images of our own (3 in turn);
//                                    the lower screen reads only those (the overlay itself is redrawn by the next frame, maybe before the lower screen's composite).
//                                    Logged: 
// DM_BOT_BANDCARD<n>=fs,w,h,qw,qh,kt,kb,t0,t1,t2,t3,b0,b1,b2,b3[,fx[,c0,c1,c2,c3]]   the bands of DM_BOT_BANDS<n> cut from the mode's own card instead (12-13, the user's pick:
//                                    ): the game's card sheet, the texture w x h of a draw of fragment shader fs (the first 2D one of that size it
//                                    samples), holds 4 cards qw x qh, left to right then top to bottom (texels, row 0 first, as a pass dump shows them); card q's top
//                                    slice, kt rows from row tq (its name), fills the top band (its shape kept, centred, as tall as the band unless the screen's width is
//                                    narrower), its bottom slice, kb rows from row bq, at the same scale at the bottom band's top, and the caption (DM_BOT_BANDS) under it
//                                    in the space left (at most its caption percent of the band); the rest of the screen is the card's frame colour. Which card: on the
//                                    GPU, the card whose frame (column fx of its top slice's middle row, default 20) is nearest the held card's fill (DM_BOT_HOLD's
//                                    picture at uv 0.02,0.02) in hue: both linear, each divided by its largest channel (the fill is a darker, greyer shade of the
//                                    frame: Air Ride's 139,30,19 against 222,2,0; plain distance picked wrong cards); no read back. c0..c3 (optional, hex RRGGBB, 0 or
//                                    - for none): card q's own fill colour to match instead of its frame (for a game whose fills and frames differ in hue). The
//                                    held fill and the four frames are logged as bytes when the fill changes (the first 16 times): . The slices are copied at the present of each frame that drew the sheet, in the replay's own
//                                    stream (3 images in turn, as the caption); none yet, or the sheet or the held card not 8 bits RGBA: the bands as above.
//                                    The main menu: Air Ride, City Trial, Top Ride, Road Trip on the 2048x1024 sheet the desk's draw 3a5a9f2a samples (binding 11).
//                                    Logged: 
typedef struct { int scr, binding, watch; uint32_t off; float v; char fs[17]; uint64_t wa[4], wh[4]; int wn, nlog; } bot_poke_t;   // wa / wh: the buffers watched and their last hashes
static bot_poke_t g_bpk[BOT_NP]; static int g_nbpk, g_bpk_cap = 300;
typedef struct { char fs[17]; uint64_t hash; int rect[4]; } bot_hov_t;   // DM_BOT_HOVER
static bot_hov_t g_bhv[24]; static int g_nbhv, g_bhv_cur = -1, g_bhv_nlog, g_bhv_wd[9], g_bhv_nwd; static char g_bhv_logfs[17]; static uint64_t g_bhv_seen[64], g_bhv_at;
enum { BOT_NH = 4 };
// img: the target the hidden draw was drawn into (img_ser its serial; lv / ly its level and layer); ncard, iser, iw x ih: the card draws after it and their icon;
// held, hser, hw x hh: the picture held in s and its icon; last_card: the last frame with card draws
typedef struct { int scr, g, armed, ncard, held, key; uint32_t x, y, w, h, lv, ly, iw, ih, hw, hh; char fs[17]; vtex *img, *s; uint64_t img_ser, iser, hser, last_card, snaps; } bot_hold_t;   // key: its n (DM_BOT_HOLD<n>)
static bot_hold_t g_bh[BOT_NH]; static int g_nbh;
typedef struct { int n, scr[8], light, rect[4], tex, last, nfs, cur; char fs[6][17]; vtex *s[2]; uint64_t at; } bot_snap_t;   // DM_BOT_SNAP<n> (gfx_vk_bottom.inc below)
static bot_snap_t g_snap[4]; static int g_nsnap = -1; static vtex *g_snap_last; static uint64_t g_snap_last_f;   // the frame's last B10G11R11 target (mode l)
static int bot_snap_here(const bot_snap_t *q, int scr) { for (int i = 0; i < q->n; i++) if (q->scr[i] == scr) return 1; return 0; }
enum { BOT_NBD = 4 };
// DM_BOT_BANDS (above): v the caption's texture as last seen (at: the frame; serial: forgotten when it goes); snap: the replay's own copies of its rectangle, taken in
// turn at the present of a frame that drew it (sl the last one, sgen its number; 0: none yet), so the lower screen never reads the game's live image (bot_band_snap)
// DM_BOT_BANDCARD (above): av the card sheet as last seen (aat, aser as v's); asnap: the replay's copies of its slices (al the last, asgen its number; 0: none yet)
typedef struct { int scr, hold, flip, sl; char fs[17]; uint32_t tw, th; int rect[4]; float kc, kp; vtex *v, *snap[3]; uint64_t at, serial, sgen;
    int card, al, trow[4], brow[4], nbox[4][4], dbox[4][4], ndots[4], lbox[2][4]; char afs[17], lfs[17]; uint32_t aw, ah, qw, qh, kt, kb, fx, kfill[4], nh, lw, lh; vtex *av, *asnap[3], *lv, *afz[3]; uint64_t aat, aser, asgen, lat, lser, fz_at, fz_t[3], hsn; int fzn, fzc; } bot_band_t;
static bot_band_t g_bbd[BOT_NBD]; static int g_nbbd;
static int bot_hold_wants(int g);
static int bot_desk_gone(int scr, uint64_t f) {   // the screen's bands' desk draw (the main menu's) not seen for 8 frames: a mode's own menu
    for (int i = 0; i < g_nbbd; i++) { const bot_band_t *b = &g_bbd[i]; if (b->scr == scr && b->sgen && b->at + 8 < f) return 1; } return 0; }
_Atomic int vkb_bot_gate = 1;   // the front end's scene gate (front_bot.inc bot_gate): 0, the rules are off
int vkb_bot_live, vkb_bot_w = 1240, vkb_bot_h = 1080;   // set by the front end (front_android.c bot_follow)
_Atomic int vkb_bot_swap;   // the lower screen's swap: 0 rules a, 1 rules b (front_bot.inc n_bottom_tap)
typedef struct { int g, g2, tz, tz2, mode, only, region, scr, held, aft, zm, layer, whole, cnt, after, pop, shade; char fs[17], vs[17]; uint32_t tw, th, pw, ph, pf, t1w, t1h; uint64_t n; } bot_rule;
typedef struct { char name[24], with[24]; int nt, ne; uint64_t raw, mk; char fs[BOT_NALT][17], efs[BOT_NALT][17]; uint32_t tw[BOT_NALT], th[BOT_NALT], pw[BOT_NALT], ph[BOT_NALT], t1w[BOT_NALT], t1h[BOT_NALT], etw[BOT_NALT], eth[BOT_NALT]; uint64_t seen, ended;
    uint32_t atl; int hs, hz, under; char sfs[17], zfs[17]; uint32_t stw, sth, ztw, zth; uint64_t started, zat; } bot_scr;   // hz: a zoom marker (^fs,tw,th, 12-13): its zoom rules (mode z) begin at its first draw in a frame (held or not)
      // hs: a start marker (>fs,tw,th): the screen's rules (not held) begin at its first draw after the signature   // e*: the end marker (the screen's rules stop at its first draw after the signature)
typedef struct { int scr, src, hasrect, isrgb, pic, lv, mir; uint64_t smask; char fs[17]; uint32_t w, h, rgb; float rect[4], light, road[6]; vtex *v; uint64_t at, serial; } bot_art;
static struct { int on, g, init, nr, cur, used; uint64_t cleared_at, scr_at, none_at, scr_gap; vtex *im[3]; bot_rule r[BOT_NR]; float src[BOT_NG][4], dst[BOT_NG][4]; int hasg[BOT_NG]; float bg[4];
    uint32_t tw, th, tf; int log; uint64_t picks, moved, made; uint64_t anchor_mask; uint8_t anch[BOT_NG]; int anchored;   /* anchor_mask: any anchor; anch: which groups (12-14: 96 groups) */ int probe, pn, ppn, pc[64], ppc[64]; char ps[64][32], pps[64][32];
    char kfs[BOT_NG][3][17]; uint32_t ktw[BOT_NG][3], kth[BOT_NG][3]; int nk[BOT_NG], khold[BOT_NG], key_hold; uint64_t key_mask; uint64_t key_at[BOT_NG]; float vxf[4]; int vlogged;
    bot_scr s[BOT_NS]; int ns, scr, scr_logged, prev; bot_art a[BOT_NA]; int na; } B = {.scr = -1, .scr_logged = -2, .prev = -1};
static int g_bot_full;   // the draw bot_pick took by a pieces rule with w (12-23: p~w) covers the whole picture (a pop-up's shade): above as it is, below in pieces
static int g_bot_zoom2, g_bot_zforce;   // the last zoom group (+1) a zoom rule takes (a range: the draw made again for each); g_bot_zforce: such a draw again, its zoom given
static int g_bot_zoom;   // vk_draw_ to draw_dyn_state: 1 + the group of a zoom rule (mode z) the draw being made took: drawn above, its viewport mapped (bot_zoom)
static uint64_t g_bot_shade_f;   // the frame such a draw was last seen in: DM_BOT_STILL holds nothing during a fade (the page before came back for a frame out of the black)
static int g_bot_shade;   // the draw bot_pick took by a rule with # (12-24): a flat shade over the whole picture (a fade to or from black), drawn above as it is and below once over all of it, not piece by piece (its edges showed as boxes)
static int g_bot_pick;   // vk_draw_ to vk_draw: 1 + the rule's group of the draw just made (or left out), to be drawn again below
static struct { uint64_t ser, at; } g_bot_layer[8];   // the layers left above (rules n..k): the image's serial, the frame it was last put on the picture
static struct { int on, n, n2, last; uint64_t f; struct { int scr; char fs[17]; uint32_t tw, th; } e[6]; } g_bot_cnt;   // DM_BOT_COUNT
static void bot_layer_add(uint64_t ser, uint64_t f) { int o = 0; for (int j = 0; j < 8; j++) { if (g_bot_layer[j].ser == ser) { o = j; break; } if (g_bot_layer[j].at < g_bot_layer[o].at) o = j; } g_bot_layer[o].ser = ser; g_bot_layer[o].at = f; }
static uint64_t g_bot_tser;   // the game's target of the last draw asked about with the lower pass closed
static int bot_scr_find(const char *n) { for (int i = 0; i < BOT_NS; i++) if (B.s[i].nt && !strcmp(B.s[i].name, n)) return i; return -1; }
static int g_bot_re;   // bot_live: the screens, rules, rectangles and art only
static void bot_fit_init(void);
static void bot_init(void) {
    if (B.init) return; B.init = 1;
    for (int n = 0; n < BOT_NS; n++) {   // the screens first: the rules and the art name them
        char k[24]; snprintf(k, sizeof k, "DM_BOT_SCREEN%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_scr *s = &B.s[n]; const char *c = strchr(v, ':'); if (!c || c == v || c - v >= (long)sizeof s->name) { LOG("[RED] [bot] %s=\"%s\" not understood (name:fs,tw,th[@pw,ph]|...)", k, v); continue; }
        memcpy(s->name, v, (size_t)(c - v)); s->name[c - v] = 0;
        { char *w = strchr(s->name, '<'); s->with[0] = 0; if (w) { *w = 0; snprintf(s->with, sizeof s->with, "%s", w + 1); } }   // name<other (12-24): only while other's signature is drawn too (this frame or the one before), whichever of them is current or left out
        { size_t l = strlen(s->name); if (l > 1 && s->name[l - 1] == '+') { s->name[l - 1] = 0; s->under = 1; } }   // name+: its rules stay on under a screen of higher priority (the ZL board over rider select, 12-13)
        char buf[512]; snprintf(buf, sizeof buf, "%s", c + 1);
        char *end = strchr(buf, '/'); if (end) *end++ = 0;
        char *st = strchr(buf, '>'); if (st) { *st++ = 0; if (sscanf(st, " %16[^,],%u,%u", s->sfs, &s->stw, &s->sth) == 3) s->hs = 1; else LOG("[RED] [bot] %s: start \"%s\" not understood (fs,tw,th)", k, st); }
        char *zt = strchr(buf, '^'); if (zt) { *zt++ = 0; if (sscanf(zt, " %16[^,],%u,%u", s->zfs, &s->ztw, &s->zth) == 3) s->hz = 1; else LOG("[RED] [bot] %s: zoom marker \"%s\" not understood (fs,tw,th)", k, zt); }
        for (char *sv = NULL, *t = end ? strtok_r(end, "|", &sv) : NULL; t && s->ne < BOT_NALT; t = strtok_r(NULL, "|", &sv)) {
            int i = s->ne; if (sscanf(t, " %16[^,],%u,%u", s->efs[i], &s->etw[i], &s->eth[i]) == 3) s->ne++; else LOG("[RED] [bot] %s: end \"%s\" not understood (fs,tw,th)", k, t); }
        for (char *sv = NULL, *t = strtok_r(buf, "|", &sv); t && s->nt < BOT_NALT; t = strtok_r(NULL, "|", &sv)) {
            int i = s->nt; s->pw[i] = s->ph[i] = 0;
            { char *q = strchr(t, '+'); s->t1w[i] = s->t1h[i] = 0; if (q) { if (sscanf(q, "+%u,%u", &s->t1w[i], &s->t1h[i]) != 2) LOG("[RED] [bot] %s: second texture \"%s\" not understood (+w,h)", k, q); *q = 0; } }
            if (sscanf(t, " %16[^,],~%u,%u", s->fs[i], &s->tw[i], &s->th[i]) == 3) { s->atl |= 1u << i; s->nt++; }   // fs,~tw,th (12-23): a first texture at least that big (Road Trip's scenes between stages: pictures larger than the screen, each its own)
            else if (sscanf(t, " %16[^,],%u,%u@%u,%u", s->fs[i], &s->tw[i], &s->th[i], &s->pw[i], &s->ph[i]) >= 3) s->nt++;
            else LOG("[RED] [bot] %s: \"%s\" not understood (fs,tw,th[@pw,ph])", k, t);
        }
        if (s->nt) B.ns = n + 1;
    }
    const char *e = getenv("DM_BOT_RULES");
    char *buf = e && *e ? strdup(e) : NULL;
    for (char *sv = NULL, *s = buf ? strtok_r(buf, ";", &sv) : NULL; s && B.nr < BOT_NR; s = strtok_r(NULL, ";", &sv)) {
        bot_rule r; memset(&r, 0, sizeof r); r.scr = -1; r.after = -1; char mt[7] = "m";
        while (*s == ' ') s++;
        const char *sl = strchr(s, '/'), *cm = strchr(s, ',');
        if (sl && (!cm || sl < cm)) { char nm[48]; size_t l = (size_t)(sl - s); if (l >= sizeof nm) l = sizeof nm - 1; memcpy(nm, s, l); nm[l] = 0;
            char *lt = strchr(nm, '<'); if (lt) { *lt = 0; r.after = bot_scr_find(lt + 1); if (r.after < 0) { LOG("[RED] [bot] rule \"%s\": no screen %s", s, lt + 1); continue; } }   // screen<before: only when reached from that screen
            r.scr = bot_scr_find(nm); if (r.scr < 0) { LOG("[RED] [bot] rule \"%s\": no screen %s", s, nm); continue; } s = (char *)sl + 1; }
        char gt[16] = ""; int nf = sscanf(s, " %15[^,],%6[^,],%16[^,],%16[^,],%u,%u,%u,%u,%u,%u,%u", gt, mt, r.fs, r.vs, &r.tw, &r.th, &r.pw, &r.ph, &r.pf, &r.t1w, &r.t1h);
        { char *q; r.g = (int)strtol(gt, &q, 10); r.g2 = r.g; if (*q == '-') r.g2 = (int)strtol(q + 1, &q, 10); if (*q == '@') { r.tz = 1 + (int)strtol(q + 1, &q, 10); r.tz2 = r.tz; if (*q == '-') r.tz2 = 1 + (int)strtol(q + 1, &q, 10); }   // a-b[@t[-u]]: pieces (mode p)
          if (q == gt || *q || r.g2 < r.g || r.g2 >= BOT_NG || r.tz < 0 || r.tz > BOT_NG || r.tz2 < r.tz || r.tz2 > BOT_NG) r.g = -1; }
        if (nf < 4 || r.g < 0 || r.g >= BOT_NG) { LOG("[RED] [bot] rule \"%s\" not understood", s); continue; }
        char m = mt[0]; r.held = strchr(mt, '~') != NULL; r.aft = strchr(mt, '>') != NULL;   /* mode..> (12-24): only after the screen's start marker in the frame, held or not */ r.zm = strchr(mt, '^') != NULL; r.layer = strchr(mt + 1, 'k') != NULL; r.whole = strchr(mt + 1, 'w') != NULL; r.shade = strchr(mt + 1, '#') != NULL; r.pop = strchr(mt + 1, '!') != NULL;   /* mode..! (12-24): DM_BOT_POP */ for (const char *q = mt + 1; *q; q++) if (*q >= '1' && *q <= '9') r.cnt = *q - '0';
        r.region = m == 'r' || (m >= 'A' && m <= 'Z'); if (m >= 'A' && m <= 'Z') m = (char)(m - 'A' + 'a');   // upper case: the same mode, with the box check of mode r
        r.mode = m == 'c' ? 0 : m == 'h' ? 2 : m == 'z' ? 3 : m == 'n' ? 4 : m == 'p' ? 5 : 1; r.only = m == 'a' ? 1 : m == 'b' ? 2 : 0; if (!strcmp(r.fs, "*")) r.fs[0] = 0; if (!strcmp(r.vs, "*")) r.vs[0] = 0;
        B.r[B.nr++] = r;
    }
    if (B.nr >= BOT_NR) LOG("[RED] [bot] DM_BOT_RULES: %d rules, the limit: any after them left out", BOT_NR);
    free(buf);
    for (int g = 0; g < BOT_NG; g++) {
        char k[16]; snprintf(k, sizeof k, "DM_BOT_G%d", g); const char *v = getenv(k); if (!v) continue;
        float *a = B.src[g], *b = B.dst[g];
        if (sscanf(v, "%f,%f,%f,%f:%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &b[0], &b[1], &b[2], &b[3]) == 8 && a[2] > 0 && a[3] > 0 && b[2] > 0 && b[3] > 0) B.hasg[g] = 1;
        else LOG("[RED] [bot] %s=\"%s\" not understood (x,y,w,h:X,Y,W,H)", k, v);
        snprintf(k, sizeof k, "DM_BOT_KEY%d", g); v = getenv(k);
        { char kh[24]; snprintf(kh, sizeof kh, "DM_BOT_KEY_HOLD%d", g); const char *hv = getenv(kh); B.khold[g] = hv && *hv ? atoi(hv) : -1; }   // this group's own hold (else DM_BOT_KEY_HOLD)
        for (const char *q = v; q && *q && B.nk[g] < 3; ) { int j = B.nk[g];   // fs,tw,th[|fs,tw,th[|fs,tw,th]]: any of them keys the group
            if (sscanf(q, "%16[^,],%u,%u", B.kfs[g][j], &B.ktw[g][j], &B.kth[g][j]) != 3) { LOG("[RED] [bot] %s=\"%s\" not understood (fs,tw,th[|fs,tw,th...])", k, v); break; }
            B.nk[g]++; if (g < 64) B.key_mask |= 1ull << g; q = strchr(q, '|'); if (q) q++; }
    }
    for (int n = 0; n < BOT_NA; n++) {
        char k[16]; snprintf(k, sizeof k, "DM_BOT_ART%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_art a; memset(&a, 0, sizeof a); a.light = 100; const char *c = strchr(v, ':'); char nm[24];
        if (!c || c == v || c - v >= (long)sizeof nm) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:fs,src,w,h[,light[,x,y,w,h]] or screen:#rrggbb)", k, v); continue; }
        memcpy(nm, v, (size_t)(c - v)); nm[c - v] = 0; a.scr = -1;
        if (strcmp(nm, "*")) {   // screen or screen|screen... (12-14: Road Trip's save select and its card keep the title menu's backdrop)
            int bad = 0; for (char *sv = NULL, *t = strtok_r(nm, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(t);
                if (i < 0) { LOG("[RED] [bot] %s: no screen %s", k, t); bad = 1; break; } if (a.scr < 0) a.scr = i; a.smask |= 1ull << i; }
            if (bad || a.scr < 0) continue; }
        char src[4] = "";
        if (c[1] == '#') { a.isrgb = 1; a.rgb = (uint32_t)strtoul(c + 2, NULL, 16); }
        else if (!strncmp(c + 1, "picture,", 8)) {   // a strip of the upper picture itself, blurred (the road going on below)
            a.lv = 2; int nf = sscanf(c + 9, "%f,%f,%f,%f,%f,%d", &a.rect[0], &a.rect[1], &a.rect[2], &a.rect[3], &a.light, &a.lv);
            if (nf < 4 || a.rect[2] <= 0 || a.rect[3] <= 0) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:picture,x,y,w,h[,light[,blur level 0..6, 7 sharp, 8..9 colour only]])", k, v); continue; }
            if (a.lv < 0) a.lv = 0; if (a.lv > 9) a.lv = 9; a.pic = 1; }   // 8, 9 (12-14): 8x5 and 4x3, only the colours   // 7: sharp, fitted against the lower screen's bottom left over its blur (front_bot.inc)
        else if (!strncmp(c + 1, "road,", 5)) {   // the road going on below in its own perspective: vx,vy the vanishing point; x,y,w,h the band of ground read (above the picture's
            // bottom); light, blur level; lx,lw the lower screen's left edge and width in the upper picture's pixels, gap the space between the screens (same pixels)
            a.lv = 1; a.road[2] = 417; a.road[3] = 1086; a.road[4] = 250;
            int nf = sscanf(c + 6, "%f,%f,%f,%f,%f,%f,%f,%d,%f,%f,%f,%f", &a.road[0], &a.road[1], &a.rect[0], &a.rect[1], &a.rect[2], &a.rect[3], &a.light, &a.lv, &a.road[2], &a.road[3], &a.road[4], &a.road[5]);
            if (nf < 6 || a.rect[2] <= 0 || a.rect[3] <= 0 || a.rect[1] <= a.road[1]) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:road,vx,vy,x,y,w,h[,light[,level[,lx,lw,gap[,bands]]]], the band below the vanishing point)", k, v); continue; }
            if (a.lv < 0) a.lv = 0; if (a.lv > 4) a.lv = 4; a.pic = 2; }
        else { a.lv = 2; int nf = sscanf(c + 1, "%16[^,],%3[^,],%u,%u,%f,%f,%f,%f,%f,%d,%d", a.fs, src, &a.w, &a.h, &a.light, &a.rect[0], &a.rect[1], &a.rect[2], &a.rect[3], &a.mir, &a.lv);
            // ,mirror,level after the rect: 1: the image mirrored at the seam (its bottom row the lower screen's top), blurred at that level (0..4): the road reflected (12-12 B);
            // 2: the image whole, fitted to the screen's width at full light, over itself blurred at that level and at the given light (the main menu's preview video)
            if (a.lv < 0) a.lv = 0; if (a.lv > 4) a.lv = 4;
            if (nf < 4) { LOG("[RED] [bot] %s=\"%s\" not understood", k, v); continue; }
            a.src = src[0] == 'T' || src[0] == 't' ? -1 : atoi(src); a.hasrect = nf >= 9 && a.rect[2] > 0 && a.rect[3] > 0; }
        B.a[B.na++] = a;
    }
    B.vxf[0] = 1; B.vxf[1] = 960; B.vxf[2] = -1; B.vxf[3] = 540; const char *vx = getenv("DM_BOT_VXF"); if (vx) sscanf(vx, "%f,%f,%f,%f", &B.vxf[0], &B.vxf[1], &B.vxf[2], &B.vxf[3]);
    B.bg[0] = B.bg[1] = B.bg[2] = 0; B.bg[3] = 1;   // transmittance 1: nothing over the background yet (the front end's composite: ONE, SRC_ALPHA)
    { const char *kh = getenv("DM_BOT_KEY_HOLD"); B.key_hold = kh ? atoi(kh) : 2; if (B.key_hold < 0) B.key_hold = 0; }   // frames a key stays on after its draw (a missed or late frame of it)
    if (g_bot_re) return;
    for (int n = 0; n < BOT_NP; n++) { char k[24]; snprintf(k, sizeof k, "DM_BOT_POKE%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_poke_t q = {0}; char sn[24] = {0}, val[24] = {0}; const char *c = strchr(v, ':');
        if (c && c > v && c - v < (long)sizeof sn) { memcpy(sn, v, (size_t)(c - v)); q.scr = bot_scr_find(sn); } else q.scr = -1;
        if (q.scr < 0 || sscanf(c + 1, "%16[^,],%d,%u,%23s", q.fs, &q.binding, &q.off, val) != 4 || (q.off & 3)) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:fs,slot,byte,value|?)", k, v); continue; }
        q.watch = val[0] == '?'; q.v = q.watch ? 0.f : strtof(val, NULL); g_bpk[g_nbpk++] = q;
        LOG("[bot] poke %d: on %s, %s binding %d byte %#x %s%g", n, sn, q.fs, q.binding, q.off, q.watch ? "watched (no change)" : "= ", q.watch ? 0. : (double)q.v); }
    { const char *pl = getenv("DM_BOT_POKE_LOGS"); if (pl && *pl) g_bpk_cap = atoi(pl); }
    for (int n = 0; n < 24; n++) { char k[24]; snprintf(k, sizeof k, "DM_BOT_HOVER%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_hov_t q; memset(&q, 0, sizeof q); unsigned long long h = 0;
        if (sscanf(v, "%16[^,],%llx,%d,%d,%d,%d", q.fs, &h, &q.rect[0], &q.rect[1], &q.rect[2], &q.rect[3]) != 6 || q.rect[2] < 2 || q.rect[3] < 2) {
            LOG("[RED] [bot] %s=\"%s\" not understood (fs,hash,x,y,w,h)", k, v); continue; }
        q.hash = h; g_bhv[g_nbhv++] = q; LOG("[bot] hover %d: %s %016llx, its name at %d,%d %dx%d of the upper picture", n, q.fs, h, q.rect[0], q.rect[1], q.rect[2], q.rect[3]); }
    { const char *hl = getenv("DM_BOT_HOVER_LOG"); if (hl && *hl) snprintf(g_bhv_logfs, sizeof g_bhv_logfs, "%s", hl); }
    g_bhv_any = g_nbhv > 0 || g_bhv_logfs[0]; { const char *hs = getenv("DM_BOT_HOVER_SLOT"); if (hs && *hs) g_bhv_slot = atoi(hs); }
    { const char *hw = getenv("DM_BOT_HOVER_WORDS"); if (hw && *hw) { int ok = 1; g_bhv_nwd = 0; const char *c = hw;
        for (int j = 0; j < 9 && *c; j++) { char *e; long v = strtol(c, &e, 10); if (e == c) { ok = 0; break; } g_bhv_wd[j] = (int)v; if (j) g_bhv_nwd++; c = *e == ',' ? e + 1 : e; if (!*e) break; }
        if (ok && (g_bhv_wd[0] < 4 || (g_bhv_wd[0] & 3) || !g_bhv_nwd)) ok = 0;
        for (int j = 1; ok && j <= g_bhv_nwd; j++) if (g_bhv_wd[j] < 0 || 4 * g_bhv_wd[j] + 4 > g_bhv_wd[0]) ok = 0;
        if (!ok) { LOG("[RED] [bot] DM_BOT_HOVER_WORDS=\"%s\" not understood (stride bytes, then word indices): every byte hashed", hw); g_bhv_wd[0] = 0; g_bhv_nwd = 0; } } }
    for (int n = 0; n < BOT_NH; n++) { char k[24]; snprintf(k, sizeof k, "DM_BOT_HOLD%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_hold_t h; memset(&h, 0, sizeof h); char sn[24] = {0}; const char *c = strchr(v, ':');
        if (c && c > v && c - v < (long)sizeof sn) { memcpy(sn, v, (size_t)(c - v)); h.scr = bot_scr_find(sn); } else h.scr = -1;
        if (h.scr < 0 || sscanf(c + 1, "%d,%u,%u,%u,%u,%16s", &h.g, &h.x, &h.y, &h.w, &h.h, h.fs) != 6 || h.g < 0 || h.g >= BOT_NG || !h.w || !h.h || h.w > 8192 || h.h > 8192) {
            LOG("[RED] [bot] %s=\"%s\" not understood (screen:group,x,y,w,h,fs)", k, v); continue; }
        h.key = n; g_bh[g_nbh++] = h; LOG("[bot] hold %d: on %s, after group %d's hidden draw, %s's card at %u,%u %ux%u held", n, sn, h.g, h.fs, h.x, h.y, h.w, h.h); }
    for (int n = 0; n < BOT_NBD; n++) { char k[24]; snprintf(k, sizeof k, "DM_BOT_BANDS%d", n); const char *v = getenv(k); if (!v || !*v) continue;   // after the holds: a band names one
        bot_band_t b; memset(&b, 0, sizeof b); b.kc = 85; b.kp = 45; b.flip = -1; char sn[24] = {0}; const char *c = strchr(v, ':');
        if (c && c > v && c - v < (long)sizeof sn) { memcpy(sn, v, (size_t)(c - v)); b.scr = bot_scr_find(sn); } else b.scr = -1;
        int nf = b.scr < 0 ? 0 : sscanf(c + 1, "%d,%16[^,],%u,%u,%d,%d,%d,%d,%f,%f,%d", &b.hold, b.fs, &b.tw, &b.th, &b.rect[0], &b.rect[1], &b.rect[2], &b.rect[3], &b.kc, &b.kp, &b.flip);
        int hk = 0; for (int i = 0; i < g_nbh; i++) hk |= g_bh[i].key == b.hold && g_bh[i].scr == b.scr;
        if (nf < 8 || !b.tw || !b.th || b.rect[2] <= 0 || b.rect[3] <= 0 || b.kc <= 0 || b.kp < 0 || !hk) {
            LOG("[RED] [bot] %s=\"%s\" not understood (screen:hold,fs,w,h,x,y,w,h[,card%%[,caption%%[,flip]]], the hold DM_BOT_HOLD<hold> on the same screen)", k, v); continue; }
        g_bbd[g_nbbd++] = b; LOG("[bot] bands %d: on %s, hold %d's card above (%.0f%%), %s's %ux%u at %d,%d %dx%d below (%.0f%%)", n, sn, b.hold, (double)b.kc, b.fs, b.tw, b.th, b.rect[0], b.rect[1], b.rect[2], b.rect[3], (double)b.kp);
        snprintf(k, sizeof k, "DM_BOT_BANDCARD%d", n); v = getenv(k); if (!v || !*v) continue;   // its bands cut from the mode's card
        bot_band_t *d = &g_bbd[g_nbbd - 1]; d->fx = 20;
        nf = sscanf(v, " %16[^,],%u,%u,%u,%u,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%u", d->afs, &d->aw, &d->ah, &d->qw, &d->qh, &d->kt, &d->kb, &d->trow[0], &d->trow[1], &d->trow[2], &d->trow[3],
                    &d->brow[0], &d->brow[1], &d->brow[2], &d->brow[3], &d->fx);
        int ok = nf >= 15 && d->qw && d->qh && d->kt && d->kb && 2 * d->qw <= d->aw && 2 * d->qh <= d->ah && d->fx < d->qw && 4 * (d->kt + d->kb) <= 8192;
        for (int q = 0; q < 4 && ok; q++) ok = d->trow[q] >= 0 && d->brow[q] >= 0 && (uint32_t)d->trow[q] + d->kt <= d->qh && (uint32_t)d->brow[q] + d->kb <= d->qh;
        const char *fc = v; for (int i = 0; i < 16 && fc; i++) { fc = strchr(fc, ','); if (fc) fc++; }   // the optional fills, after fx
        for (int q = 0; q < 4 && fc && *fc && ok; q++) { char *e2; while (*fc == ' ') fc++; unsigned long c = *fc == '-' ? 0 : strtoul(fc, &e2, 16);
            if (*fc != '-' && (e2 == fc || c > 0xFFFFFF)) ok = 0; else d->kfill[q] = *fc == '-' || !c ? 0 : 0x1000000u | (uint32_t)c;
            fc = strchr(fc, ','); if (fc) fc++; }
        if (!ok) { LOG("[RED] [bot] %s=\"%s\" not understood (fs,w,h,qw,qh,kt,kb,t0,t1,t2,t3,b0,b1,b2,b3[,fx[,c0,c1,c2,c3]], 4 cards qw x qh inside w x h, each slice inside its card, fills hex RRGGBB or -)", k, v); continue; }
        d->card = 1; LOG("[bot] bands %d: cut from %s's %ux%u card sheet (cards %ux%u; top %u rows from %d,%d,%d,%d; bottom %u rows from %d,%d,%d,%d; frame column %u; fills %06x %06x %06x %06x)", n, d->afs, d->aw, d->ah,
            d->qw, d->qh, d->kt, d->trow[0], d->trow[1], d->trow[2], d->trow[3], d->kb, d->brow[0], d->brow[1], d->brow[2], d->brow[3], d->fx,
            d->kfill[0] & 0xFFFFFF, d->kfill[1] & 0xFFFFFF, d->kfill[2] & 0xFFFFFF, d->kfill[3] & 0xFFFFFF);
        // DM_BOT_BANDNAME<n>=nh,(nx0,ny0,nx1,ny1,dx0,dy0,dx1,dy1) x 4 (12-13, the user: , the name
        // , ): each card's name lifted off its card (the box nx0..nx1 x ny0..ny1, card pixels, as stored) into a cell of its own nh rows
        // (centred in it; the compositor draws it over the top band), and the name's box and its dots' box (dx..) left white in the slices
        snprintf(k, sizeof k, "DM_BOT_BANDNAME%d", n); v = getenv(k); if (!v || !*v) continue;
        int t[33], nt = 0; const char *pc2 = v; while (nt < 33 && pc2 && *pc2) { char *e3; long x = strtol(pc2, &e3, 10); if (e3 == pc2) break; t[nt++] = (int)x; pc2 = strchr(e3, ','); if (pc2) pc2++; }
        int nok = nt == 33 && t[0] >= 8 && t[0] <= 512;
        for (int q = 0; q < 4 && nok; q++) for (int j = 0; j < 2 && nok; j++) { const int *r = &t[1 + q * 8 + j * 4];
            nok = r[0] >= 0 && r[1] >= 0 && r[2] > r[0] && r[3] > r[1] && (uint32_t)r[2] <= d->qw && (uint32_t)r[3] <= d->qh && r[3] - r[1] <= t[0]; }
        // DM_BOT_BANDNAME_DOTS=1|0 x 4 (12-13, the user: ; one box over both had taken Road Trip's mountain tip and Air Ride's
        // swoosh with them): the dots' box lifted into the cell too, below the name as on the card (0: only left out of the slices)
        const char *dv = getenv("DM_BOT_BANDNAME_DOTS"); for (int q = 0; q < 4; q++) { d->ndots[q] = 0; if (dv && *dv) { while (*dv == ' ' || *dv == ',') dv++; d->ndots[q] = *dv == '1'; while (*dv && *dv != ',') dv++; } }
        // the cell: the name's box bottom-aligned in its first nh - 24 rows, the dots' box 2 rows under that (the shader tells them apart by row: the names keyed by their
        // near black, the dots by the card's frame colour; 12-13 the cards' art moves when a mode is picked, the user: )
        for (int q = 0; q < 4 && nok; q++) nok = t[0] >= 48 && t[4 + q * 8] - t[2 + q * 8] <= t[0] - 24 && t[8 + q * 8] - t[6 + q * 8] <= 22;
        if (!nok) { LOG("[RED] [bot] %s=\"%s\" not understood (nh, then per card nx0,ny0,nx1,ny1,dx0,dy0,dx1,dy1: 33 numbers, boxes inside a card, each at most nh rows)", k, v); continue; }
        d->nh = (uint32_t)t[0]; for (int q = 0; q < 4; q++) for (int j = 0; j < 4; j++) { d->nbox[q][j] = t[1 + q * 8 + j]; d->dbox[q][j] = t[5 + q * 8 + j]; }
        LOG("[bot] bands %d: the names lifted into cells of %u rows (Air Ride's %d,%d..%d,%d), names and dots left out of the slices", n, d->nh, d->nbox[0][0], d->nbox[0][1], d->nbox[0][2], d->nbox[0][3]);
        // DM_BOT_BANDLESSON<n>=fs,w,h,tx0,ty0,tx1,ty1,ix0,iy0,ix1,iy1 (12-13, the user: ): the Lessons tile's lettering
        // and its icon, from the w x h sheet fs samples (the desk's), copied under the name cells; the compositor draws them (their white) when no mode's card is held
        snprintf(k, sizeof k, "DM_BOT_BANDLESSON%d", n); v = getenv(k); if (!v || !*v) continue;
        int lb[8]; int nl = sscanf(v, " %16[^,],%u,%u,%d,%d,%d,%d,%d,%d,%d,%d", d->lfs, &d->lw, &d->lh, &lb[0], &lb[1], &lb[2], &lb[3], &lb[4], &lb[5], &lb[6], &lb[7]);
        int lok = nl == 11 && d->lw && d->lh;
        for (int j = 0; j < 2 && lok; j++) { const int *r = &lb[j * 4]; lok = r[0] >= 0 && r[1] >= 0 && r[2] > r[0] && r[3] > r[1] && (uint32_t)r[2] <= d->lw && (uint32_t)r[3] <= d->lh && (uint32_t)(r[2] - r[0]) <= d->qw && r[3] - r[1] <= 512; }
        if (!lok) { d->lfs[0] = 0; d->lw = d->lh = 0; LOG("[RED] [bot] %s=\"%s\" not understood (fs,w,h, then the lettering's box and the icon's: 11 values)", k, v); continue; }
        memcpy(d->lbox, lb, sizeof lb); LOG("[bot] bands %d: Lessons' lettering %d,%d..%d,%d and icon %d,%d..%d,%d from %s's %ux%u sheet", n, lb[0], lb[1], lb[2], lb[3], lb[4], lb[5], lb[6], lb[7], d->lfs, d->lw, d->lh); }
    { const char *v = getenv("DM_BOT_COUNT"); char cb[200], *cs = NULL; snprintf(cb, sizeof cb, "%s", v ? v : ""); g_bot_cnt.on = 0;   // [screen:]fs,tw,th|...  (0,0: any size): the first for the screen up counts; a second entry of the same screen right after it (12-24) where the first finds nothing (two or more)
        for (char *t = strtok_r(cb, "|", &cs); t && g_bot_cnt.on < 6; t = strtok_r(NULL, "|", &cs)) { char *c = strchr(t, ':'); int i = g_bot_cnt.on; if (c) *c = 0; g_bot_cnt.e[i].scr = c ? bot_scr_find(t) : -1; if (c && g_bot_cnt.e[i].scr < 0) { LOG("[RED] [bot] DM_BOT_COUNT: no screen %s", t); continue; } if (sscanf(c ? c + 1 : t, "%16[^,],%u,%u", g_bot_cnt.e[i].fs, &g_bot_cnt.e[i].tw, &g_bot_cnt.e[i].th) == 3) g_bot_cnt.on++; } }
    B.log = getenv("DM_BOT_LOG") != NULL; B.probe = getenv("DM_BOT_PROBE") != NULL;
    const char *an = getenv("DM_BOT_ANCHOR"); for (const char *q = an; q && *q; ) { char *e2; long g = strtol(q, &e2, 10); if (e2 == q) break; if (g >= 0 && g < BOT_NG) { B.anch[g] = 1; B.anchor_mask = 1; } q = *e2 == ',' ? e2 + 1 : e2; if (!*e2 || *e2 != ',') break; }
    for (int g = 0; g < 64 && g < BOT_NG; g++) if (B.key_mask >> g & 1) { B.anch[g] = 1; B.anchor_mask = 1; }   // (keys: groups 0..63)
    for (int i = 0; i < B.nr; i++) if (B.r[i].scr >= 0 && B.r[i].g >= 0 && B.r[i].g < BOT_NG) { B.anch[B.r[i].g] = 1; B.anchor_mask = 1; }
    int nsc = 0; for (int i = 0; i < B.ns; i++) nsc += B.s[i].nt > 0;
    bot_fit_init();
    LOG("[bot] lower screen HUD: %d rule(s), %d screen(s), %d art entr%s, keyed groups %#llx", B.nr, nsc, B.na, B.na == 1 ? "y" : "ies", (unsigned long long)B.key_mask);
}
// the lower screen's current screen (DM_BOT_SCREEN name), "" for none: front_bot.inc's tap to select reads it (12-13)
const char *vkb_bot_screen(void) { int i = B.scr; return i >= 0 && i < BOT_NS ? B.s[i].name : ""; }
static void bot_scr_set(int i, uint64_t f) {
    if (i != B.scr) { if (i < 0) B.none_at = f; else { B.scr_gap = B.scr < 0 && B.none_at ? f - B.none_at : 0; B.scr_at = f; } }   // DM_BOT_SNAP_WAIT: when it came, after how long a gap
    if (B.scr >= 0 && B.scr != i) B.prev = B.scr;   // the screen before (none between them not counted): rules "screen<before/" (12-13)
    B.scr = i;
    if (B.scr_logged != i) { LOG("[bot] screen: %s (frame %llu, was %s)", i >= 0 ? B.s[i].name : "none", (unsigned long long)f, B.scr_logged >= 0 ? B.s[B.scr_logged].name : "none"); B.scr_logged = i; }
}
// a texture or target the art takes: forgotten when it goes (gfx_vk.c vkb_frame_forget)
static void bot_art_forget(uint64_t serial) { for (int i = 0; i < B.na; i++) if (B.a[i].v && B.a[i].serial == serial) { B.a[i].v = NULL; B.a[i].at = 0; }
    for (int i = 0; i < g_nbbd; i++) if (g_bbd[i].v && g_bbd[i].serial == serial) { g_bbd[i].v = NULL; g_bbd[i].at = 0; }   // (a band's caption too
    for (int i = 0; i < g_nbbd; i++) if (g_bbd[i].av && g_bbd[i].aser == serial) { g_bbd[i].av = NULL; g_bbd[i].aat = 0; }   // and its card sheet)
    for (int i = 0; i < g_nbbd; i++) if (g_bbd[i].lv && g_bbd[i].lser == serial) { g_bbd[i].lv = NULL; g_bbd[i].lat = 0; } }   // (and DM_BOT_BANDLESSON's sheet)
// the draw's box in the game picture's pixels from the top left (attribute 0's x, y of the vertices it draws, DM_BOT_VXF); 0: not known (no rule r takes it)
// Kirby Air Riders' UI (12-23): no vertex buffer; storage buffer 0 is one unit square's corners (48 bytes), buffer 1 a 224-byte record for each instance: words 0-3 its x (wide, skew, 0, left), 4-7 its y
// upwards (skew, tall, 0, top), both in the 1920x1080 picture's pixels from its top left
static int bot_ubox(const p_draw *dw, const p_draw_idx *di, float *bx) {
    const p_bind_buf *q = &D.ssbo[0][0], *u = &D.ssbo[0][1]; if (!q->addr || q->size != 48 || !u->addr || u->size < 224 || u->size % 224 || (di && di->ind) || (dw && dw->ind)) return 0;
    int n = di ? di->instances : dw ? dw->instances : 1; if (n < 1) n = 1; if ((uint64_t)n * 224 > u->size) n = (int)(u->size / 224); if (n > 64) n = 64;
    if (!mtl_addr(u->addr, (size_t)n * 224, NULL, NULL)) return 0;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < n; i++) { float m[8]; memcpy(m, (const void *)(uintptr_t)(u->addr + (uint64_t)i * 224), sizeof m);
        for (int c = 0; c < 4; c++) { float a = (float)(c & 1), b = (float)(c >> 1), x = m[0] * a + m[1] * b + m[3], y = -(m[4] * a + m[5] * b + m[7]);
            if (!(x > -1e5f && x < 1e5f && y > -1e5f && y < 1e5f)) return 0;
            if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; } }
    bx[0] = x0; bx[1] = y0; bx[2] = x1; bx[3] = y1; return 1;
}
static int bot_vbox(const p_draw *dw, const p_draw_idx *di, float *bx) {
    va_st a; memcpy(&a, &D.attr[0], 4);
    if (a.fmt != NVN_FORMAT_RG32F && a.fmt != NVN_FORMAT_RGB32F && a.fmt != NVN_FORMAT_RGBA32F) return 0;
    const NVNbufferRange *r = &D.vbuf[a.stream]; uint32_t st = D.stream[a.stream].stride; if (!r->address || !st || D.stream[a.stream].divisor) return 0;
    int n = di ? di->count : dw ? dw->count : 0; if (n <= 0 || n > 4096 || (di && (di->ind || !di->ibuf)) || (dw && dw->ind)) return 0;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < n; i++) {
        int64_t v;
        if (di) { const uint8_t *ib = (const uint8_t *)(uintptr_t)di->ibuf;
                  v = di->itype == 0 ? ib[i] : di->itype == 1 ? ((const uint16_t *)ib)[i] : ((const uint32_t *)ib)[i]; v += di->base_vertex; }
        else v = (int64_t)dw->first + i;
        uint64_t at = (uint64_t)v * st + a.offset; if (v < 0 || at + 8 > r->size) return 0;
        float f[2]; memcpy(f, (const void *)(uintptr_t)(r->address + at), 8);
        float x = f[0] * B.vxf[0] + B.vxf[1], y = f[1] * B.vxf[2] + B.vxf[3];
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    bx[0] = x0; bx[1] = y0; bx[2] = x1; bx[3] = y1; return 1;
}
// A fragment shader's answer for each prefix kept on the shader (bfm): every draw asked bot_pick's 143 rules, 30 screens, 28 art entries and the bands by prefix, a strlen
// and strncmp each, 3.4% of Kirby Air Riders' replay thread (12-17, AYN Thor). The prefixes live in B, K and g_bbd, written when they are read from the environment and
// not after, so a prefix is known by its address (bfm_idx: 1 + its number, by an open table of addresses). DM_BOT_FS_MEMO=0 (env.txt): compared at every ask, as before
enum { BFM_CAP = 1024, BFM_TAB = 2048 };
static const char *g_bfm_p[BFM_CAP]; static int g_bfm_n; static uint16_t g_bfm_t[BFM_TAB];
static int g_bfm_off;   // bot_live: the prefixes written again, their addresses the same: compared at every ask from then on (a test's)
static int bfm_on(void) { static int v = -1; if (g_bfm_off) return 0; if (v < 0) { const char *e = getenv("DM_BOT_FS_MEMO"); v = !(e && *e == '0'); if (!v) LOG("[bot] DM_BOT_FS_MEMO=0: every prefix compared at every draw"); } return v; }
static int bfm_idx(const char *fs) {   // the prefix's number, or -1 (the table full)
    uint32_t h = (uint32_t)(((uint64_t)(uintptr_t)fs * 0x9E3779B97F4A7C15ull) >> 53) & (BFM_TAB - 1);
    for (int i = 0; i < BFM_TAB; i++, h = (h + 1) & (BFM_TAB - 1)) { int v = g_bfm_t[h];
        if (!v) { if (g_bfm_n >= BFM_CAP) return -1; g_bfm_p[g_bfm_n] = fs; g_bfm_t[h] = (uint16_t)++g_bfm_n; return g_bfm_n - 1; }
        if (g_bfm_p[v - 1] == fs) return v - 1; }
    return -1;
}
static int bot_fs_is(const pipe_key *k, const char *fs) {
    vshader *s = k->sh[1]; if (!s) return 0;
    int i = bfm_on() ? bfm_idx(fs) : -1;
    if (i < 0 || (!s->bfm && !(s->bfm = calloc(2 * BFM_CAP / 64, sizeof *s->bfm)))) return !strncmp(s->key, fs, strlen(fs));
    uint64_t b = 1ull << (i & 63); int w = i >> 6;
    if (!(s->bfm[w] & b)) { s->bfm[w] |= b; if (!strncmp(s->key, fs, strlen(fs))) s->bfm[BFM_CAP / 64 + w] |= b; }
    return !!(s->bfm[BFM_CAP / 64 + w] & b);
}
// DM_BOT_LIVE=<path> (12-23, for layout work on a screen that takes minutes to reach; off by default): that file's DM_BOT_ lines are read again when it changes, and the
// screens, rules, rectangles, art and taps made again from them (not the holds, bands, snaps). A line taken out of the file keeps its last value: give it empty
_Atomic int vkb_bot_regen;
static void bot_live(uint64_t now) {
    static const char *p; static int in; static uint64_t at; static struct timespec mt; if (!in) { in = 1; p = getenv("DM_BOT_LIVE"); if (p && !*p) p = NULL; }
    if (!p || now < at + 20) return; at = now;
    struct stat st; if (stat(p, &st)) return; if (!mt.tv_sec) { mt = st.st_mtim; return; } if (st.st_mtim.tv_sec == mt.tv_sec && st.st_mtim.tv_nsec == mt.tv_nsec) return;
    FILE *f = fopen(p, "r"); if (!f) return; mt = st.st_mtim; char *l = NULL; size_t c = 0; ssize_t n; int k = 0;
    while ((n = getline(&l, &c, f)) > 0) { while (n && (l[n - 1] == '\n' || l[n - 1] == '\r')) l[--n] = 0; char *e = strchr(l, '='); if (strncmp(l, "DM_BOT_", 7) || !e) continue; *e = 0; setenv(l, e + 1, 1); k++; }
    free(l); fclose(f);
    memset(B.s, 0, sizeof B.s); memset(B.hasg, 0, sizeof B.hasg); memset(B.nk, 0, sizeof B.nk); memset(B.a, 0, sizeof B.a); B.key_mask = 0; B.ns = B.nr = B.na = 0; B.scr = B.prev = -1; B.scr_logged = -2;
    g_bfm_off = 1; B.init = 0; g_bot_re = 1; bot_init(); g_bot_re = 0; atomic_fetch_add(&vkb_bot_regen, 1); LOG("[bot] live: %d settings read again, %d rules", k, B.nr);
}
// under vk_draw_, after the draw's pass is prepared and its textures resolved: the rule that takes it (1 + its index), or 0
// DM_BOT_FIT=g:scale|g:scale   (12-23, the user on the counts: ) group g,
// taken by rules of mode r (whole pieces whose middle lies in its first rectangle): what its pieces cover, the most of the last 45 to 90 frames, is put in the middle of its second rectangle, as big
// as fits there, at most scale times
static struct { int g; float mx, in[4], out[4], u[2][4], l[8]; uint64_t at, w0, ls; int cur; } g_ft[4]; static int g_nft;
// the fits' settled mappings (12-24, Road Trip's Top Ride: the laps, a layer looked up by the pixel's position, stood where the group's own rectangles had put them): each its own
// variant of the shaders that ask for the position (pipe_key.bot = group + 1 + 256 * (its index + 1)); never reused, so a cached pipeline stays right
static struct { int g; float r[8]; } g_ftv[96]; static int g_nftv;
static void bot_fit_var(int i, int g, uint64_t f) {
    float q[8]; memcpy(q, B.src[g], 16); memcpy(q + 4, B.dst[g], 16); int same = 1; for (int j = 0; j < 8; j++) if (fabsf(q[j] - g_ft[i].l[j]) > .25f) same = 0;
    if (!same) { memcpy(g_ft[i].l, q, sizeof q); g_ft[i].ls = f; }
    if (g_ft[i].cur && f - g_ft[i].ls < 6) return;   // still growing: the last settled one
    for (int v = 0; v < g_nftv; v++) { if (g_ftv[v].g != g) continue; int ok = 1; for (int j = 0; j < 8; j++) if (fabsf(q[j] - g_ftv[v].r[j]) > .25f) ok = 0; if (ok) { g_ft[i].cur = v + 1; return; } }
    if (g_nftv < 96) { g_ftv[g_nftv].g = g; memcpy(g_ftv[g_nftv].r, q, sizeof q); g_ft[i].cur = ++g_nftv; }
}
static int bot_fit_key(int g) { for (int i = 0; i < g_nft; i++) if (g_ft[i].g == g) return g + 1 + 256 * g_ft[i].cur; return g + 1; }
static void bot_fit_init(void) {
    g_nft = 0; const char *e = getenv("DM_BOT_FIT"); char b[96]; snprintf(b, sizeof b, "%s", e ? e : "");
    for (char *sv = NULL, *t = strtok_r(b, "|", &sv); t && g_nft < 4; t = strtok_r(NULL, "|", &sv)) { int g; float m;
        if (sscanf(t, "%d:%f", &g, &m) != 2 || g < 0 || g >= BOT_NG || !B.hasg[g]) { LOG("[RED] [bot] DM_BOT_FIT \"%s\" not understood (group:scale)", t); continue; }
        memset(&g_ft[g_nft], 0, sizeof g_ft[0]); g_ft[g_nft].g = g; g_ft[g_nft].mx = m; memcpy(g_ft[g_nft].in, B.src[g], 16); memcpy(g_ft[g_nft].out, B.dst[g], 16); g_nft++; }
}
static const float *mp_rect(int g, const float *own);   // DM_BOT_PLAN_MOVE (gfx_vk_items.inc)
static const float *bot_fit_in(int g) { for (int i = 0; i < g_nft; i++) if (g_ft[i].g == g) return g_ft[i].in; return B.src[g]; }
static void bot_fit_note(int g, const float *b, uint64_t f) {
    for (int i = 0; i < g_nft; i++) { if (g_ft[i].g != g) continue; const float *a = g_ft[i].in;
        float q[4] = {b[0] > a[0] ? b[0] : a[0], b[1] > a[1] ? b[1] : a[1], b[2] < a[0] + a[2] ? b[2] : a[0] + a[2], b[3] < a[1] + a[3] ? b[3] : a[1] + a[3]}; if (q[2] <= q[0] || q[3] <= q[1]) return;
        int fresh = !g_ft[i].at || g_ft[i].at + 30 < f;
        if (fresh) { memcpy(g_ft[i].u[0], q, 16); memcpy(g_ft[i].u[1], q, 16); g_ft[i].w0 = f; }
        else if (f - g_ft[i].w0 >= 45) { memcpy(g_ft[i].u[0], g_ft[i].u[1], 16); memcpy(g_ft[i].u[1], q, 16); g_ft[i].w0 = f; }
        g_ft[i].at = f; float m[4];
        for (int j = 0; j < 4; j++) { float *x = &g_ft[i].u[1][j]; if (j < 2 ? q[j] < *x : q[j] > *x) *x = q[j]; float y = g_ft[i].u[0][j]; m[j] = j < 2 ? (*x < y ? *x : y) : (*x > y ? *x : y); }
        const float *o = mp_rect(g, g_ft[i].out); float w = m[2] - m[0], h = m[3] - m[1], sc = g_ft[i].mx; if (o[2] / w < sc) sc = o[2] / w; if (o[3] / h < sc) sc = o[3] / h;
        B.src[g][0] = m[0]; B.src[g][1] = m[1]; B.src[g][2] = w; B.src[g][3] = h; B.dst[g][2] = w * sc; B.dst[g][3] = h * sc; B.dst[g][0] = o[0] + (o[2] - w * sc) / 2; B.dst[g][1] = o[1] + (o[3] - h * sc) / 2; bot_fit_var(i, g, f); }
}
static void bot_picked_note(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, vtex *t1, uint64_t f);   // DM_BOT_PICKED
static void mi_map(const pipe_key *k, const vtex *t0, const vtex *t1, int g); static void mi_seen(const vtex *t0, const float *bx); static void mi_hud(const vtex *t0); static void mi_live(const tc_stage *t); static void mi_draws(const char *key, const tc_stage *t, uint32_t pw, uint32_t ph, int cnt, int inst);   // DM_BOT_ITEMS (gfx_vk_items.inc)
// DM_BOT_OFFER=screen:cw,ch:iw,ih:y,pitch,n:g1:g2:g0 (12-24, the user:  nine):
// three cards, each drawn into a cw x ch image with its stat's picture (iw x ih, the very texture its row in the column of n stats has); the three rows found that way, from the left:
// groups g1.. g1+2 (picture and number) and g2.. g2+2 (bar) take that row's cell (the source of g1 / g2 is the first row's), g0 hides the column. Not all three known: these groups are off (all n shown)
static struct { int gen, sc, cw, ch, iw, ih, n, g1, g2, g0, on, row[3], nc; float y, pitch; uint64_t rser[12], cf; struct { uint64_t tgt, icon, at; } c[12]; struct { float x; uint64_t ser; } h[4]; } OFR = {.gen = -1};
static void bot_offer_note(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, const vtex *t0, uint32_t pw, uint32_t ph, uint64_t f) {
    if (OFR.gen != atomic_load(&vkb_bot_regen)) { OFR.gen = atomic_load(&vkb_bot_regen); OFR.on = 0; OFR.sc = -1; OFR.nc = 0; memset(OFR.rser, 0, sizeof OFR.rser); char nm[24]; const char *e = getenv("DM_BOT_OFFER");
        if (e && *e && (sscanf(e, " %23[^:]:%d,%d:%d,%d:%f,%f,%d:%d:%d:%d", nm, &OFR.cw, &OFR.ch, &OFR.iw, &OFR.ih, &OFR.y, &OFR.pitch, &OFR.n, &OFR.g1, &OFR.g2, &OFR.g0) != 11 || OFR.n < 3 || OFR.n > 12 || OFR.pitch < 1 ||
            OFR.g1 < 0 || OFR.g2 < 0 || OFR.g0 < 0 || OFR.g1 + 2 >= BOT_NG || OFR.g2 + 2 >= BOT_NG || OFR.g0 >= BOT_NG || (OFR.sc = bot_scr_find(nm)) < 0)) { LOG("[RED] [bot] DM_BOT_OFFER=\"%s\" not understood (screen:cw,ch:iw,ih:y,pitch,n:g1:g2:g0)", e); OFR.sc = -1; }
        if (OFR.sc >= 0) { for (int i = 0; i < 3; i++) B.hasg[OFR.g1 + i] = B.hasg[OFR.g2 + i] = 0; B.hasg[OFR.g0] = 0; } }
    if (OFR.sc < 0 || !t0) return;
    if ((int)t0->w == OFR.iw && (int)t0->h == OFR.ih) {
        if ((int)pw == OFR.cw && (int)ph == OFR.ch && P.cv[0]) { int o = 0; for (int i = 0; i < 12; i++) { if (OFR.c[i].tgt == P.cv[0]->serial) { o = i; break; } if (OFR.c[i].at < OFR.c[o].at) o = i; }   // a card's picture (the last one drawn into it: its outline goes first)
            int kn = 0, ko = 0; for (int i = 0; i < OFR.n; i++) { kn |= OFR.rser[i] == t0->serial; ko |= OFR.rser[i] && OFR.rser[i] == OFR.c[o].icon; }
            if (OFR.c[o].tgt == P.cv[0]->serial && ko && !kn && OFR.c[o].at + 30 > f) return;   // (its outline, not a row's picture: the picture of the frame before stays)
            OFR.c[o].tgt = P.cv[0]->serial; OFR.c[o].icon = t0->serial; OFR.c[o].at = f; }
        else if (B.scr == OFR.sc && pw == 1920) { float b[4]; if (!bot_vbox(dw, di, b) && !bot_ubox(dw, di, b)) return; float r = ((b[1] + b[3]) / 2 - OFR.y) / OFR.pitch; int i = (int)(r + .5f); if (b[0] < 200 && r > -.4f && i < OFR.n && fabsf(r - i) < .3f) OFR.rser[i] = t0->serial; }
        return; }
    if (B.scr != OFR.sc || pw != 1920 || (int)t0->w != OFR.cw || (int)t0->h != OFR.ch) return;
    if (OFR.cf != f) { OFR.cf = f; OFR.nc = 0; } float b[4]; if (OFR.nc >= 4 || (!bot_vbox(dw, di, b) && !bot_ubox(dw, di, b))) return;
    for (int i = 0; i < OFR.nc; i++) if (OFR.h[i].ser == t0->serial) return;
    OFR.h[OFR.nc].x = b[0] + b[2]; OFR.h[OFR.nc++].ser = t0->serial;
    if (OFR.nc != 3) return;   // (three cards of this frame: the rows, from the left)
    int o[3] = {0, 1, 2}, row[3]; for (int i = 0; i < 2; i++) for (int j = i + 1; j < 3; j++) if (OFR.h[o[j]].x < OFR.h[o[i]].x) { int q = o[i]; o[i] = o[j]; o[j] = q; }
    int ok = 1; for (int i = 0; i < 3; i++) { row[i] = -1; uint64_t ic = 0; for (int j = 0; j < 12; j++) if (OFR.c[j].tgt == OFR.h[o[i]].ser) ic = OFR.c[j].icon; for (int j = 0; ic && j < OFR.n; j++) if (OFR.rser[j] == ic) row[i] = j; ok &= row[i] >= 0; }
    ok = ok && row[0] != row[1] && row[1] != row[2] && row[0] != row[2];
    if (ok == OFR.on && (!ok || !memcmp(row, OFR.row, sizeof row))) return;
    LOG("[bot] offer: rows %d %d %d of the stats (frame %llu)%s", row[0], row[1], row[2], (unsigned long long)f, ok ? "" : ": all shown"); OFR.on = ok; memcpy(OFR.row, row, sizeof row); B.hasg[OFR.g0] = ok;
    static int hg = -1; static float s1[4], s2[4]; if (hg != OFR.gen) { hg = OFR.gen; memcpy(s1, B.src[OFR.g1], 16); memcpy(s2, B.src[OFR.g2], 16); }   // the first row's cells, as set
    for (int i = 0; i < 3; i++) { B.hasg[OFR.g1 + i] = B.hasg[OFR.g2 + i] = ok; if (!ok) continue; memcpy(B.src[OFR.g1 + i], s1, 16); memcpy(B.src[OFR.g2 + i], s2, 16); B.src[OFR.g1 + i][1] += OFR.pitch * row[i]; B.src[OFR.g2 + i][1] += OFR.pitch * row[i]; } }
// DM_BOT_TRACK=screen|screen:g:fs,tw,th:x (12-24): on those screens group g's source rectangle goes with that draw (its left edge at x where the rectangle is given for): the
// Road Trip's stage track slides off to the left as the challenge's card comes, below it stays where it is. Until the draw comes in a frame the group takes nothing
// (what is beside the game's picture is clipped away before any of this: from there on front_bot.inc shows the last picture of it. g_bot_trk: for how many frames the draw is at x)
_Atomic int g_bot_trk, g_bot_trk_r[4];
static struct { char scr[80], fs[20]; int g, in; uint32_t w, h; float x, own; uint64_t f, seen; } AN = {.g = -1};
static void bot_anchor(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, const vtex *t0, uint64_t f) {
    static int gen = -1; if (gen != atomic_load(&vkb_bot_regen)) { gen = atomic_load(&vkb_bot_regen); const char *e = getenv("DM_BOT_TRACK"); AN.g = -1; AN.in = 0; AN.f = 0;
        if (e && *e) { if (sscanf(e, " %79[^:]:%d:%16[0-9a-f],%u,%u:%f", AN.scr, &AN.g, AN.fs, &AN.w, &AN.h, &AN.x) != 6 || AN.g < 0 || AN.g >= BOT_NG || !B.hasg[AN.g]) { LOG("[RED] [bot] DM_BOT_TRACK=\"%s\" not understood (screen|..:group:fs,tw,th:x)", e); AN.g = -1; } else AN.own = B.src[AN.g][0]; } }
    if (AN.g < 0) return;
    int in = B.scr >= 0 && B.scr < BOT_NS && strstr(AN.scr, B.s[B.scr].name) != NULL; if (!in) { if (AN.in) { B.src[AN.g][0] = AN.own; atomic_store(&g_bot_trk, 0); } AN.in = 0; AN.f = 0; return; }
    if (!AN.in || AN.f != f) { if (AN.f != f) { B.src[AN.g][0] = -100000.f; if (AN.seen + 1 < f) atomic_store(&g_bot_trk, 0); } AN.in = 1; AN.f = f; }
    float q[4]; if (t0 && t0->w == AN.w && t0->h == AN.h && bot_fs_is(k, AN.fs) && (bot_ubox(dw, di, q) || bot_vbox(dw, di, q))) { B.src[AN.g][0] = AN.own + q[0] - AN.x;
        if (AN.seen != f) { AN.seen = f; for (int i = 0; i < 4; i++) atomic_store(&g_bot_trk_r[i], (int)B.dst[AN.g][i]); atomic_store(&g_bot_trk, fabsf(q[0] - AN.x) < .5f ? atomic_load(&g_bot_trk) + 1 : 0); } } }
// DM_BOT_HUDKEEP_CLEAN=fs|fs (12-24): those shaders' draws taken by a rule are sparkles: counted, so that the stats picture (front_bot.inc DM_BOT_HUDKEEP) is never taken under them
_Atomic unsigned g_bot_spark;
static void bot_spark_note(const pipe_key *k) {
    static int gen = -1, n; static char fs[4][17]; if (gen != atomic_load(&vkb_bot_regen)) { gen = atomic_load(&vkb_bot_regen); n = 0; const char *e = getenv("DM_BOT_HUDKEEP_CLEAN"); while (e && *e && n < 4) { if (sscanf(e, " %16[0-9a-f]", fs[n]) == 1) n++; e = strchr(e, '|'); if (e) e++; } }
    for (int i = 0; i < n; i++) if (bot_fs_is(k, fs[i])) { atomic_fetch_add(&g_bot_spark, 1); return; } }
static void bot_still_note(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, const vtex *t0, uint64_t f);
static uint64_t g_bot_unsure;   // DM_BOT_SETTLE: the frame a signature was not counted in: the screen before stays for it
// DM_BOT_WATCH=1 (12-25, the single-screen app): no lower screen, but which of the game's screens is up is still told (vkb_bot_screen, for DM_PAD_SPIN); no draw is taken
static int bot_watch(void) { static int w = -1; if (w < 0) { const char *e = getenv("DM_BOT_WATCH"); w = e && *e == '1'; } return w; }
static int bot_pick(const pipe_key *k, const p_draw *dw, const p_draw_idx *di) {
    if (B.on || (!vkb_bot_live && !bot_watch())) return 0;
    bot_init(); if (!B.nr && !B.ns && !B.na) return 0;
    if (!P.bot) bot_live(atomic_load(&g_presents));
    const tc_stage *t = k->sh[1] && g_tc[1].s == k->sh[1] && g_tc[1].n > 0 ? &g_tc[1] : NULL; const vtex *t0 = t ? t->e[0].v : NULL, *t1 = t && t->n > 1 ? t->e[1].v : NULL;   // (no g_vt_gen check: it changes within a draw's own staging, and hid most textures, 12-12)
    if (t0) mi_hud(t0); mi_live(t); if (t && k->sh[1]) mi_draws(k->sh[1]->key, t, P.active && P.bot ? B.tw : P.w, P.active && P.bot ? B.th : P.h, di ? di->count : dw ? dw->count : 0, di ? di->instances : dw ? dw->instances : 0);
    if (t0 && tl_on(t0->w, t0->h)) { static const vtex *lt; static uint64_t lp; if (lt != t0 || atomic_load(&g_presents) - lp > 30) TEXL(t0, "drawn with by %.8s, layers %u", k->sh[1]->key, t0->layers); lt = t0; lp = atomic_load(&g_presents); }
    int below = P.active && P.bot;   // the lower screen's pass open: the game's target is the one before it
    uint32_t pw = below ? B.tw : P.w, ph = below ? B.th : P.h, pf = below ? B.tf : P.cv[0] ? (uint32_t)P.cv[0]->fmt : 0;
    uint64_t now = atomic_load(&g_presents), f = now + 1;
    static struct { int a, b, c; uint64_t d, s, f; const void *p; } dl;   // the draw just asked about: one asked again (the lower pass closed for it) is not counted twice
    int da = di ? di->count : dw ? dw->count : 0, db = di ? di->base_vertex : dw ? dw->first : 0, dc = di ? di->base_instance : dw ? dw->base_instance : 0; uint64_t dd = di ? di->ibuf : 0, ds = t0 ? t0->serial : 0;
    int again = dl.f == f && dl.a == da && dl.b == db && dl.c == dc && dl.d == dd && dl.s == ds && dl.p == (const void *)k->sh[1]; dl.p = k->sh[1]; dl.a = da; dl.b = db; dl.c = dc; dl.d = dd; dl.s = ds; dl.f = f;
    if (!again) bot_offer_note(k, dw, di, t0, pw, ph, f);
    if (pw == 1920) { bot_anchor(k, dw, di, t0, f); bot_still_note(k, dw, di, t0, f); }
    if (B.probe && !again) {   // DM_BOT_PROBE: the frame's set of HUD draws (fragment shader, first texture), logged when it changes (bot_present)
        if (pw == 1920 && ph == 1080 && k->sh[1]) { char sg[32]; snprintf(sg, sizeof sg, "%.8s:%ux%u", k->sh[1]->key, t0 ? t0->w : 0, t0 ? t0->h : 0);
            if (t0 && t1 && t0->w == pw && t0->h == ph) { size_t l = strlen(sg); snprintf(sg + l, sizeof sg - l, "+%ux%u", t1->w, t1->h); }   // (a masked piece: its own picture's size too)
            int fd = 0; for (int i = 0; i < B.pn; i++) if (!strcmp(B.ps[i], sg)) { fd = 1; B.pc[i]++; break; }
            if (!fd && B.pn < 64) { B.pc[B.pn] = 1; snprintf(B.ps[B.pn++], 32, "%s", sg); } }
    }
    if (B.probe) {   // (also the draws like the one before: a map's masked pieces, 12-23) DM_BOT_ORDER=screen (a test's): one frame's draws in their order, 60 frames after that screen comes up
        static const char *os; static int oi = -1; static uint64_t o0, od; if (oi != atomic_load(&vkb_bot_regen)) { oi = atomic_load(&vkb_bot_regen); o0 = 0; os = getenv("DM_BOT_ORDER"); if (os && !*os) os = NULL; }   // (names a|b)
        if (os) { if (B.scr < 0 || !strstr(os, B.s[B.scr].name)) o0 = 0; else if (!o0) { o0 = f; od = f + 60; }
            else if (f > od + 1 && f < o0 + 1500) od += 400;   // (again every 400 frames: pieces that come in late)
            else if (f == od || f == od + 1) { float q[4] = {0, 0, 0, 0}; int hb = bot_ubox(dw, di, q) || bot_vbox(dw, di, q); if (hb && pw == 1920) mi_seen(t0, q);
                LOG("[bot] order %d: fs %.8s t0 %ux%u #%llu t1 %ux%u #%llu%s target %ux%u vk%u n%d box%d %.0f,%.0f-%.0f,%.0f", (int)(f - od), k->sh[1] ? k->sh[1]->key : "-", t0 ? t0->w : 0, t0 ? t0->h : 0, (unsigned long long)(t0 ? t0->serial : 0), t1 ? t1->w : 0, t1 ? t1->h : 0, (unsigned long long)(t1 ? t1->serial : 0), again ? " again" : "", pw, ph, pf, da, hb, q[0], q[1], q[2], q[3]);
                static const char *od2; static int o2i; if (!o2i) { o2i = 1; od2 = getenv("DM_BOT_ORDER_SB"); }   // DM_BOT_ORDER_SB=fs|fs: those draws' vertex storage buffers too, their first 64 words
                char f8[9] = ""; if (k->sh[1]) snprintf(f8, sizeof f8, "%.8s", k->sh[1]->key);
                if (od2 && f == od && f8[0] && strstr(od2, f8)) for (int sb = 0; sb < 6; sb++) { const p_bind_buf *u = &D.ssbo[0][sb]; if (!u->addr || !mtl_addr(u->addr, (size_t)u->size, NULL, NULL)) continue;
                    char o[900]; int l = 0; for (int w = 0; w < 64 && (uint64_t)w * 4 + 4 <= u->size; w++) { float x; uint32_t v; memcpy(&v, (const void *)(uintptr_t)(u->addr + 4u * (uint32_t)w), 4); memcpy(&x, &v, 4);
                        l += v == 0 ? snprintf(o + l, sizeof o - (size_t)l, " 0") : (x > 1e-4f && x < 1e5f) || (x < -1e-4f && x > -1e5f) ? snprintf(o + l, sizeof o - (size_t)l, " %.5g", x) : snprintf(o + l, sizeof o - (size_t)l, " x%x", v); if (l > 870) break; }
                    LOG("[bot] order sb%d %u bytes first %d inst %d+%d:%s", sb, (unsigned)u->size, db, dc, di ? di->instances : dw ? dw->instances : 1, o); } } } }
    if (g_bot_cnt.on && !again) { int ci = 0; while (ci < g_bot_cnt.on && g_bot_cnt.e[ci].scr >= 0 && g_bot_cnt.e[ci].scr != B.scr) ci++;
        int c1 = ci; if (ci + 1 < g_bot_cnt.on && B.scr >= 0 && g_bot_cnt.e[ci].scr == B.scr && g_bot_cnt.e[ci + 1].scr == B.scr && !bot_fs_is(k, g_bot_cnt.e[ci].fs)) ci++;
        if (ci < g_bot_cnt.on && (!g_bot_cnt.e[ci].tw || (t0 && t0->w == g_bot_cnt.e[ci].tw && t0->h == g_bot_cnt.e[ci].th)) && bot_fs_is(k, g_bot_cnt.e[ci].fs)) {
            if (g_bot_cnt.f != f) { if (!g_bot_cnt.n && g_bot_cnt.n2 > 1) g_bot_cnt.n = g_bot_cnt.n2; g_bot_cnt.n2 = 0; if (g_bot_cnt.n != g_bot_cnt.last) LOG("[bot] count: %d of %s a frame", g_bot_cnt.n, g_bot_cnt.e[ci].fs); g_bot_cnt.last = g_bot_cnt.n; g_bot_cnt.n = 0; g_bot_cnt.f = f; }
            int ct = di ? di->count : dw ? dw->count : 0, in = di ? di->instances : dw ? dw->instances : 1;
            *(ci > c1 ? &g_bot_cnt.n2 : &g_bot_cnt.n) += (ct >= 6 ? ct / 6 : 1) * (in > 0 ? in : 1); } }
    // DM_BOT_SCRNOT=screen:fs,tw,th (12-23): not that screen in a frame with this draw before its signature (Road Trip's save card has the next stage map's route line; the map has no side buttons)
    // (12-24: screen:..|screen:.., and the frame after it too, the draw may come after the signature: the Rewards List while the Checklist's grid is drawn, the way back)
    static struct { int i, hold; char fs[20]; uint32_t w, h; uint64_t at; } sn[8]; static int sng = -1, snn;
    if (sng != atomic_load(&vkb_bot_regen)) { sng = atomic_load(&vkb_bot_regen); snn = 0; char b2[400], nm[24], *sv = NULL; const char *e = getenv("DM_BOT_SCRNOT"); snprintf(b2, sizeof b2, "%s", e ? e : "");
        for (char *q = strtok_r(b2, "|", &sv); q; q = strtok_r(NULL, "|", &sv)) { if (snn < 8 && (sn[snn].hold = 1) && sscanf(q, " %23[^:]:%16[0-9a-f],%u,%u,%d", nm, sn[snn].fs, &sn[snn].w, &sn[snn].h, &sn[snn].hold) >= 4 && (sn[snn].i = bot_scr_find(nm)) >= 0) sn[snn++].at = 0;
            else LOG("[RED] [bot] DM_BOT_SCRNOT: \"%s\" not understood (screen:fs,tw,th[,frames after it])", q); } }
    // DM_BOT_SETTLE=screen:frames[<from]|... (12-24, the user: ): such a screen counts only once its signature came that many frames running (from: only when coming from that screen). The Checklist opening
    // after a race drew one frame that looked like the City Trial vote or the box counter, and the main menu one like the ZL board: a wrong layout flashed on both screens
    static int stg = -1; static uint64_t stm, st_at[BOT_NS]; static int st_run[BOT_NS], st_n[BOT_NS], st_from[BOT_NS];
    if (stg != atomic_load(&vkb_bot_regen)) { stg = atomic_load(&vkb_bot_regen); stm = 0; const char *e = getenv("DM_BOT_SETTLE"); char b2[200], *sv = NULL; snprintf(b2, sizeof b2, "%s", e ? e : "");
        for (char *q = strtok_r(b2, "|", &sv); q; q = strtok_r(NULL, "|", &sv)) { char nm[24] = "", fr[24] = ""; int n = 0, got = sscanf(q, " %23[^:]:%d<%23s", nm, &n, fr), i = bot_scr_find(nm), w = got == 3 ? bot_scr_find(fr) : -1; if (got >= 2 && i >= 0 && n > 0 && (got < 3 || w >= 0)) { stm |= 1ull << i; st_n[i] = n; st_from[i] = w; } else LOG("[RED] [bot] DM_BOT_SETTLE: \"%s\" not understood (screen:frames[<from])", q); } }
    uint64_t snm = 0; for (int i = 0; i < snn; i++) { if (sn[i].at != f && t0 && t0->w == sn[i].w && t0->h == sn[i].h && bot_fs_is(k, sn[i].fs)) sn[i].at = f; if (sn[i].at && sn[i].at + (uint64_t)sn[i].hold >= f) snm |= 1ull << sn[i].i; }
    for (int i = 0; i < B.ns; i++) { bot_scr *s = &B.s[i]; if (!s->nt || s->seen == f) continue;   // the screens' signatures
        for (int j = 0; j < s->nt; j++) if (bot_fs_is(k, s->fs[j]) && t0 && (s->atl >> j & 1 ? t0->w >= s->tw[j] && t0->h >= s->th[j] : t0->w == s->tw[j] && t0->h == s->th[j]) && (!s->pw[j] || (pw == s->pw[j] && ph == s->ph[j])) && (!s->t1w[j] || (t1 && t1->w == s->t1w[j] && t1->h == s->t1h[j]))) {
            s->raw = f; if ((snm >> i & 1) || s->name[0] == '_') break;   // _name: a mark for name<_name only, never the screen itself
            if (s->with[0]) { int w = bot_scr_find(s->with); if (w < 0 || B.s[w].raw + 1 < f) break; }
            if (stm >> i & 1) { if (st_at[i] != f) { st_run[i] = st_at[i] + 1 == f ? st_run[i] + 1 : 1; st_at[i] = f; } if (B.scr != i && st_run[i] < st_n[i] && (st_from[i] < 0 || B.scr == st_from[i])) { g_bot_unsure = f; break; } }
            s->seen = f; if (B.scr < 0 || i < B.scr) bot_scr_set(i, f); break; } }
    if (B.scr >= 0 && B.s[B.scr].hz && B.s[B.scr].zat != f) { bot_scr *s = &B.s[B.scr];   // its zoom marker (12-13: course select's music note, the name plate drawn after it)
        if (bot_fs_is(k, s->zfs) && t0 && t0->w == s->ztw && t0->h == s->zth) s->zat = f; }
    if (B.scr >= 0 && B.s[B.scr].hs && B.s[B.scr].mk != f && t0 && t0->w == B.s[B.scr].stw && t0->h == B.s[B.scr].sth && bot_fs_is(k, B.s[B.scr].sfs)) B.s[B.scr].mk = f;
    if (B.scr >= 0 && B.s[B.scr].seen == f && B.s[B.scr].hs && B.s[B.scr].started != f) { bot_scr *s = &B.s[B.scr];   // its start marker (12-13: the lobby's options, after the riders' tags)
        if (bot_fs_is(k, s->sfs) && t0 && t0->w == s->stw && t0->h == s->sth) s->started = f; }
    if (B.scr >= 0 && B.s[B.scr].seen == f && B.s[B.scr].ended != f) { bot_scr *s = &B.s[B.scr];   // the current screen's end marker, after its signature
        for (int j = 0; j < s->ne; j++) if (bot_fs_is(k, s->efs[j]) && t0 && t0->w == s->etw[j] && t0->h == s->eth[j]) { s->ended = f; break; } }
    if (!vkb_bot_live) return 0;   // DM_BOT_WATCH: the screen is known now
    for (int i = 0; i < B.na; i++) { bot_art *a = &B.a[i]; if (a->isrgb || !bot_fs_is(k, a->fs)) continue;   // the art's draws
        vtex *v = a->src < 0 ? (below ? NULL : P.cv[0]) : t && a->src < t->n ? t->e[a->src].v : NULL;
        if (v && v->w == a->w && v->h == a->h) { a->v = v; a->at = f; a->serial = v->serial; } }
    for (int i = 0; i < g_nbbd && t; i++) { bot_band_t *b = &g_bbd[i]; if (!bot_fs_is(k, b->fs)) continue;   // DM_BOT_BANDS: the caption's texture (the first 2D one of its size)
        for (int j = 0; j < t->n; j++) { vtex *v = t->e[j].v; if (v && v->w == b->tw && v->h == b->th && v->type == VK_IMAGE_TYPE_2D) { b->v = v; b->at = f; b->serial = v->serial; break; } } }
    for (int i = 0; i < g_nbbd && t; i++) { bot_band_t *b = &g_bbd[i]; if (!b->card || !bot_fs_is(k, b->afs)) continue;   // DM_BOT_BANDCARD: the card sheet (the same way)
        for (int j = 0; j < t->n; j++) { vtex *v = t->e[j].v; if (v && v->w == b->aw && v->h == b->ah && v->type == VK_IMAGE_TYPE_2D) { b->av = v; b->aat = f; b->aser = v->serial; break; } } }
    for (int i = 0; i < g_nbbd && t; i++) { bot_band_t *b = &g_bbd[i]; if (!b->lw || !bot_fs_is(k, b->lfs)) continue;   // DM_BOT_BANDLESSON: the Lessons tile's sheet (the same way)
        for (int j = 0; j < t->n; j++) { vtex *v = t->e[j].v; if (v && v->w == b->lw && v->h == b->lh && v->type == VK_IMAGE_TYPE_2D) { b->lv = v; b->lat = f; b->lser = v->serial; break; } } }
    if (B.scr >= 0) bot_picked_note(  /* (12-23: also a draw like the one before: a page's pictures and tags differ only by their record and second texture) */ k, dw, di, t && t->n > 1 ? t->e[1].v : NULL, f);
    if (!B.nr) return 0;
    int gate = atomic_load(&vkb_bot_gate);   // the scene the rules are for (front_bot.inc bot_gate); a keyed group's own key is its gate, a screen rule's its screen
    for (uint64_t m = B.key_mask; m; m &= m - 1) { int g = __builtin_ctzll(m);
        for (int j = 0; j < B.nk[g]; j++) if (bot_fs_is(k, B.kfs[g][j]) && t0 && t0->w == B.ktw[g][j] && t0->h == B.kth[g][j]) { B.key_at[g] = f; break; } }
    if (!below) g_bot_tser = P.cv[0] ? P.cv[0]->serial : 0;
    if (g_bot_tser) for (int i = 0; i < 8; i++) if (g_bot_layer[i].ser == g_bot_tser && g_bot_layer[i].at + 3 > f) {   // drawn on a layer left above; a layer put on it is one too
        for (int j = 0; t && j < t->n; j++) { const vtex *v = t->e[j].v; if (v && v->w == pw && v->h == ph && (uint32_t)v->fmt == pf && v->serial != g_bot_tser) bot_layer_add(v->serial, f); }
        return 0; }
    // DM_BOT_POP=screen:fs,tw,th (12-24, the user: ): a pop-up over that screen is up while this draw of it was seen in the last two frames; a rule
    // with ! in its mode counts only then, and never takes a draw over the whole target (the pop-up's veil, on both screens). GOT IT! slid in cut up between the screens
    static int pog = -1, pos; static char pofs[17]; static uint32_t pow_, poh; static uint64_t poat;
    if (pog != atomic_load(&vkb_bot_regen)) { pog = atomic_load(&vkb_bot_regen); pos = -1; char nm[24]; const char *e = getenv("DM_BOT_POP"); if (e && *e && (sscanf(e, " %23[^:]:%16[0-9a-f],%u,%u", nm, pofs, &pow_, &poh) != 4 || (pos = bot_scr_find(nm)) < 0)) LOG("[RED] [bot] DM_BOT_POP=\"%s\" not understood (screen:fs,tw,th)", e); }
    if (pos >= 0 && t0 && t0->w == pow_ && t0->h == poh && bot_fs_is(k, pofs)) poat = f;
    int pop = pos >= 0 && B.scr == pos && poat && poat + 2 >= f;
    float bx[4]; int hasbx = -1; g_bot_shade = 0;
    for (int i = 0; i < B.nr; i++) {
        const bot_rule *r = &B.r[i];
        if (!B.hasg[r->g] || (r->pop && !pop)) continue;
        if (r->after >= 0 && B.prev != r->after) continue;
        if (r->cnt && (r->cnt != g_bot_cnt.last || g_bot_cnt.f + 3 < f)) continue;
        if (r->scr >= 0) { if ((B.scr != r->scr && !(B.s[r->scr].under && B.scr >= 0 && B.scr < r->scr && B.s[r->scr].seen + 1 >= f && B.s[B.scr].seen != f)) ||   /* under: until the screen over it draws its signature (its own draws after it) */ (!r->held && (B.s[r->scr].seen != f || (B.s[r->scr].hs && B.s[r->scr].started != f))) || B.s[r->scr].ended == f || (r->aft && B.s[r->scr].mk != f) || (r->zm && B.s[r->scr].hz && B.s[r->scr].zat != f)) continue; }   // and not past its end marker   // not its screen, or before the screen's signature this frame
        else if (r->g >= 0 && r->g < 64 && (B.key_mask >> r->g & 1)) { if (!B.key_at[r->g] || B.key_at[r->g] + (uint64_t)(B.khold[r->g] >= 0 ? B.khold[r->g] : B.key_hold) < f) continue; }   // its panel not on screen lately
        else if (!gate) continue;
        if (r->only && r->only - 1 != atomic_load(&vkb_bot_swap)) continue;   // the other half of the swap
        if (r->pw && (pw != r->pw || ph != r->ph)) continue;
        if (r->pf && pf != r->pf) continue;
        if (r->fs[0] && !bot_fs_is(k, r->fs)) continue;
        if (r->vs[0] && strncmp(k->sh[0]->key, r->vs, strlen(r->vs))) continue;
        if (r->tw == 65535) { if (t0) continue; }   // 65535,65535: a draw with no texture of its own bound yet (12-13: the loading Kirby's eyes, their sheet still loading)
        else if (r->tw && (!t0 || t0->w != r->tw || t0->h != r->th)) continue;
        if (r->t1w && (!t1 || t1->w != r->t1w || t1->h != r->t1h)) continue;
        if (r->mode == 2 && r->scr >= 0 && bot_hold_wants(r->g) && bot_desk_gone(r->scr, f)) continue;   // 12-13, the user (;
            // ): in a mode's own menu (the main menu's desk not drawn for 8 frames) the preview video stays on its box above, as the
            // game draws it; the held card (caught as it faded) is for the main menu's panel only
        if (r->region) {
            if (hasbx < 0) { hasbx = bot_vbox(dw, di, bx) || bot_ubox(dw, di, bx);
                if (B.log && hasbx && B.vlogged < 400) { B.vlogged++; LOG("[bot] box fs %.8s tex %ux%u: %.0f,%.0f - %.0f,%.0f", k->sh[1] ? k->sh[1]->key : "-", t0 ? t0->w : 0, t0 ? t0->h : 0, bx[0], bx[1], bx[2], bx[3]); } }
            if (!hasbx) continue;
            float cx = (bx[0] + bx[2]) / 2, cy = (bx[1] + bx[3]) / 2; const float *s = bot_fit_in(r->g);
            if (cx < s[0] || cy < s[1] || cx > s[0] + s[2] || cy > s[1] + s[3]) continue;
        }
        if (r->pop) { if (hasbx < 0) hasbx = bot_vbox(dw, di, bx) || bot_ubox(dw, di, bx); if (hasbx && bx[0] < 4 && bx[1] < 4 && bx[2] > 1916 && bx[3] > 1076) continue; }
        if (r->shade) { if (hasbx < 0) hasbx = bot_vbox(dw, di, bx) || bot_ubox(dw, di, bx); if (!hasbx || bx[0] > 4 || bx[1] > 4 || bx[2] < 1916 || bx[3] < 1076) continue; g_bot_shade = 1; g_bot_shade_f = f; }
        if (r->mode == 5 && r->tz && !B.hasg[r->tz - 1]) continue;
        if (g_nft && r->region && r->mode == 1) bot_fit_note(r->g, bx, f);
        g_bot_full = 0; if (r->whole) { if (hasbx < 0) hasbx = bot_vbox(dw, di, bx) || bot_ubox(dw, di, bx); g_bot_full = hasbx && bx[0] < 4 && bx[1] < 4 && bx[2] > 1916 && bx[3] > 1076; }
        if (r->layer && t0) bot_layer_add(t0->serial, f);
        if (r->mode == 4) return 0;   // mode n: left as it is (the rules after it not asked)
        bot_spark_note(k);
        if (!below || r->mode) { B.r[i].n++; B.picks++; }   // (a draw is asked twice while the lower pass is open, the second time only if it was not moved: counted once)
        if (r->mode != 2 && t1) mi_map(k, t0, t1, r->g);
        if (r->mode != 2) { B.tw = pw; B.th = ph; B.tf = pf; }   // (a hidden draw opens no lower pass: the target it names stays)
        return i + 1;
    }
    if (B.log && t0 && t0->h != 1 && ((t0->w == 68 && t0->h == 68) || (t0->w == 120 && t0->h == 120)) && k->sh[1] && !strncmp(k->sh[1]->key, "1e0f2e9d", 8)) {   // 12-13 probe: the loading Kirby left above
        static int nk; if (nk < 80) { nk++; float q[4] = {0, 0, 0, 0}; int hb = bot_vbox(dw, di, q);
            LOG("[bot] kirby left above: tex %ux%u target %ux%u fmt %d, frame %llu, screen %d, key6 at %llu key7 at %llu, gate %d, below %d, box %d %.0f,%.0f-%.0f,%.0f",
                t0->w, t0->h, pw, ph, pf, (unsigned long long)f, B.scr, (unsigned long long)B.key_at[6], (unsigned long long)B.key_at[7], gate, below, hb, q[0], q[1], q[2], q[3]); } }
    return 0;
}
static vtex *bot_image(int i) {
    if (B.im[i] && B.im[i]->w == (uint32_t)vkb_bot_w && B.im[i]->h == (uint32_t)vkb_bot_h) return B.im[i];
    tex_t t; memset(&t, 0, sizeof t); t.magic = MAGIC('T', 'E', 'X', 0); t.serial = ~0ull - 100 - (uint64_t)i; t.d.target = NVN_TEXTURE_TARGET_2D; t.d.format = NVN_FORMAT_RGBA8_SRGB;   // 12-13: sRGB as the game's HUD target (vk43):
    // the draws write linear colour, which a plain RGBA8 image kept unencoded (dark, oversaturated: );
    // the composite views it as UNORM (front_bot.inc bc_bot_set): the encoded bytes, as the upper screen shows them
    t.d.width = (uint32_t)vkb_bot_w; t.d.height = (uint32_t)vkb_bot_h; t.d.depth = 1; t.d.levels = 1;
    B.im[i] = vt_create(&t);   // an older image of another size is left (a change of the lower screen's size is rare)
    if (B.im[i]) LOG("[bot] lower screen image %d: %ux%u vk%d", i, B.im[i]->w, B.im[i]->h, B.im[i]->fmt);
    return B.im[i];
}
// DM_BOT_UNDER=g|g (12-23, the user on the races' map: ): those groups' draws go into an image of their own
// (as large, three in turn as the lower screen's), laid under the frame's other pieces at its present (bot_under_end), whatever order the game draws them in
// DM_BOT_MASK_OPEN=g:x,y|g:x,y: those groups' shaders look their mask up (by the pixel's position) at that one spot of the game's target (from the top left as shown), its
// solid middle: the piece is no longer cut to the mask's shape
static struct { int gen, used, any; uint8_t g[BOT_NG], open[BOT_NG]; float at[BOT_NG][2]; uint64_t cleared_at; vtex *im[3]; VkImageView v[3], tv[3]; VkFramebuffer fb[3]; vtex *tim[3]; VkDescriptorSet ds[3]; VkDescriptorPool dp; VkPipeline pipe; } UN = {.gen = -1};
static void bot_under_init(void) {
    UN.gen = atomic_load(&vkb_bot_regen); UN.any = 0; memset(UN.g, 0, sizeof UN.g); memset(UN.open, 0, sizeof UN.open); char b[200], *sv = NULL;
    const char *e = getenv("DM_BOT_UNDER"); snprintf(b, sizeof b, "%s", e ? e : "");
    for (char *t = strtok_r(b, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int g = atoi(t); if (g >= 0 && g < BOT_NG) { UN.g[g] = 1; UN.any = 1; } }
    e = getenv("DM_BOT_MASK_OPEN"); snprintf(b, sizeof b, "%s", e ? e : ""); sv = NULL;
    for (char *t = strtok_r(b, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int g; float x, y; if (sscanf(t, "%d:%f,%f", &g, &x, &y) == 3 && g >= 0 && g < BOT_NG) { UN.open[g] = 1; UN.at[g][0] = x; UN.at[g][1] = y; } else LOG("[RED] [bot] DM_BOT_MASK_OPEN: \"%s\" not understood (g:x,y)", t); }
}
static vtex *bot_under_image(int i) {
    if (UN.im[i] && UN.im[i]->w == (uint32_t)vkb_bot_w && UN.im[i]->h == (uint32_t)vkb_bot_h) return UN.im[i];
    tex_t t; memset(&t, 0, sizeof t); t.magic = MAGIC('T', 'E', 'X', 0); t.serial = ~0ull - 110 - (uint64_t)i; t.d.target = NVN_TEXTURE_TARGET_2D; t.d.format = NVN_FORMAT_RGBA8_SRGB;
    t.d.width = (uint32_t)vkb_bot_w; t.d.height = (uint32_t)vkb_bot_h; t.d.depth = 1; t.d.levels = 1;
    UN.im[i] = vt_create(&t); UN.v[i] = VK_NULL_HANDLE; if (UN.im[i]) LOG("[bot] under: image %d %ux%u vk%d", i, UN.im[i]->w, UN.im[i]->h, UN.im[i]->fmt); return UN.im[i];
}
// rp_prepare_ while a draw is drawn again below: the pass of the current lower screen image, cleared first in a frame
static int mp_prepare(void); static void mp_frame(uint64_t now); static void mp_quad(VkCommandBuffer c, int i, vtex *u, VkImageView uv, uint64_t now); static int mp_live(void);   // DM_BOT_PLAN (gfx_vk_items.inc)
static int bot_prepare(void) {
    if (B.on == 2) return mp_prepare();
    if (P.active) return 1;
    if (UN.gen != atomic_load(&vkb_bot_regen)) bot_under_init();
    int un = UN.any && UN.g[B.g]; vtex *v = un ? bot_under_image(B.cur) : bot_image(B.cur); if (!v) return 0;
    lsnap_drop_all(); memset(P.cv, 0, sizeof P.cv); P.dv = NULL; memset(g_bcrt_pend, 0, sizeof g_bcrt_pend); g_dup_mask = 0;
    uint64_t now = atomic_load(&g_presents) + 1;
    if ((un ? UN.cleared_at : B.cleared_at) != now) {
        VkCommandBuffer c = cb(); if (!c) return 0;
        VkClearColorValue cc; memcpy(cc.float32, B.bg, sizeof B.bg); VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        vkCmdClearColorImage(c, v->img, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &all);
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        if (un) UN.cleared_at = now; else B.cleared_at = now;
    }
    rp_key k; memset(&k, 0, sizeof k); k.color[0] = v->fmt; k.ncolor = 1; k.samples = 1;
    VkImageView iv = view_get(v, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, VK_IMAGE_ASPECT_COLOR_BIT, NULL); if (!iv) return 0;
    VkRenderPass rp = rp_get(&k); if (!rp) return 0;
    struct { VkImageView v[9]; uint32_t w, h, l; } fk; memset(&fk, 0, sizeof fk); fk.v[0] = iv; fk.w = v->w; fk.h = v->h; fk.l = 1;
    VkFramebuffer fb = nvn_hm_get(&g_fbs, &fk);
    if (!fb) {
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &iv, .width = v->w, .height = v->h, .layers = 1};
        if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &fb) != VK_SUCCESS) { RED_ONCE(190, "[bot] framebuffer %ux%u failed", v->w, v->h); return 0; }
        nvn_hm_put(&g_fbs, &fk, fb);
    }
    P.cv[0] = v; P.clv[0] = P.cly[0] = 0;
    P.rp = rp; P.key = k; P.w = v->w; P.h = v->h; P.layers = 1; P.fb = fb; P.layered = 0; P.bot = 1;
    if (un) UN.used = 1; else B.used = 1;
    return 1;
}
// draw_dyn_state, a draw of a zoom rule (mode z, 12-13, the user: ): drawn in the game's own target, its viewport mapped so that
// the group's rectangle of the picture fills its other rectangle there (the group's X,Y,W,H in the game picture's pixels, not the lower screen's), the scissor that rectangle
static void bot_zoom(VkViewport *v, VkRect2D *sc) {
    const float *a = B.src[g_bot_zoom - 1], *b = B.dst[g_bot_zoom - 1];
    float sx = b[2] / a[2], sy = b[3] / a[3];
    float ay = g_origin_ll ? (float)P.h - a[1] - a[3] : a[1], by = g_origin_ll ? (float)P.h - b[1] - b[3] : b[1];
    v->x = b[0] + (v->x - a[0]) * sx; v->width *= sx;
    v->y = by + (v->y - ay) * sy; v->height *= sy;
    float x0 = b[0] < 0 ? 0 : b[0], y0 = by < 0 ? 0 : by, x1 = b[0] + b[2], y1 = by + b[3];
    if (x1 > (float)P.w) x1 = (float)P.w; if (y1 > (float)P.h) y1 = (float)P.h;
    *sc = (VkRect2D){{(int32_t)x0, (int32_t)y0}, {x1 > x0 ? (uint32_t)(x1 - x0) : 0, y1 > y0 ? (uint32_t)(y1 - y0) : 0}};
}
// draw_dyn_state while drawing below: the game picture's rectangle of group B.g onto its lower screen rectangle (x and y scaled apart), the scissor inside both
static void bot_map(VkViewport *v, VkRect2D *sc) {
    const float *a = B.src[B.g], *b = B.dst[B.g];
    float sx = b[2] / a[2], sy = b[3] / a[3];
    // the rectangles are given from the top left as shown; with the lower-left origin the target's rows are stored bottom up (and shown flipped), so is the image below
    float ay = g_origin_ll ? (float)B.th - a[1] - a[3] : a[1], by = g_origin_ll ? (float)P.h - b[1] - b[3] : b[1];
    v->x = b[0] + (v->x - a[0]) * sx; v->width *= sx;
    v->y = by + (v->y - ay) * sy; v->height *= sy;
    float x0 = b[0] + ((float)sc->offset.x - a[0]) * sx, y0 = by + ((float)sc->offset.y - ay) * sy;
    float x1 = x0 + (float)sc->extent.width * sx, y1 = y0 + (float)sc->extent.height * sy;
    if (AN.in && B.g == AN.g) { x0 = b[0]; x1 = b[0] + b[2]; }   // (DM_BOT_TRACK: pieces the game has beside its picture)
    if (x0 < b[0]) x0 = b[0]; if (y0 < by) y0 = by; if (x1 > b[0] + b[2]) x1 = b[0] + b[2]; if (y1 > by + b[3]) y1 = by + b[3];
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > (float)P.w) x1 = (float)P.w; if (y1 > (float)P.h) y1 = (float)P.h;
    *sc = (VkRect2D){{(int32_t)x0, (int32_t)y0}, {x1 > x0 ? (uint32_t)(x1 - x0) : 0, y1 > y0 ? (uint32_t)(y1 - y0) : 0}};
}
// mtl_present: the image drawn into this frame (or none) for the front end, and the next one for the next frame; the background art of this frame into *ao
// (its texture's serial into *aser: the front end is told when it goes)
static void bot_hold_end(bot_hold_t *h);
// DM_BOT_BANDS: at the present of a frame that drew the caption (the desk's draw sampled it), its rectangle copied in the replay's own stream into the next of b's 3
// images (the game's live overlay is redrawn by the next frame, whose chunks may reach the queue before the lower screen's composite: never read there). 1: copied
static int bot_band_snap(bot_band_t *b, const vtex *p) {
    int rx = b->rect[0] < 0 ? 0 : b->rect[0], ry = b->rect[1] < 0 ? 0 : b->rect[1];
    int rw = b->rect[0] + b->rect[2] > (int)p->w ? (int)p->w - rx : b->rect[0] + b->rect[2] - rx, rh = b->rect[1] + b->rect[3] > (int)p->h ? (int)p->h - ry : b->rect[1] + b->rect[3] - ry;
    if (rw <= 0 || rh <= 0 || p->type != VK_IMAGE_TYPE_2D || p->aspect != VK_IMAGE_ASPECT_COLOR_BIT) return 0;
    int n = (b->sl + 1) % 3; vtex *s = b->snap[n];
    if (!s || s->fmt != p->fmt || s->w != (uint32_t)rw || s->h != (uint32_t)rh) {
        if (s) { b->snap[n] = NULL; vt_destroy(s); }
        tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 140 - 3 * (uint64_t)(b - g_bbd) - (uint64_t)n; x.d.target = NVN_TEXTURE_TARGET_2D;
        x.d.format = p->desc.format; x.d.width = (uint32_t)rw; x.d.height = (uint32_t)rh; x.d.depth = 1; x.d.levels = 1;
        s = vt_create(&x);
        if (!s || s->fmt != p->fmt || !(s->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(s->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            RED_ONCE(224, "[bot] bands: no image for the caption's snapshot (vk%d %dx%d: made as vk%d): the blur instead", p->fmt, rw, rh, s ? s->fmt : 0); if (s) vt_destroy(s); return 0; }
        b->snap[n] = s; LOG("[bot] bands: caption snapshot image %d %ux%u vk%d", n, s->w, s->h, s->fmt); }
    VkCommandBuffer c = cb(); if (!c) return 0;   // (ends no pass: none is open at the present)
    VkImageCopy r; memset(&r, 0, sizeof r); r.extent = (VkExtent3D){(uint32_t)rw, (uint32_t)rh, 1};
    r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.srcOffset = (VkOffset3D){rx, ry, 0};
    cb_barrier();   // after the game's writes to the overlay and the last reads of this snapshot (3 frames back)
    vkCmdCopyImage(C->cb, p->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    cb_barrier();   // before the next frame's writes to the overlay, and before the lower screen's read (a later submission)
    b->sl = n; b->sgen++;
    return 1;
}
// DM_BOT_BANDCARD: the same for the card sheet p, at the present of a frame that drew it: each card's top slice then its bottom slice (stored rows as they are), the 4
// cards one under another, into the next of b's 3 images (qw x 4 (kt + kb)). 1: copied
// a mode's own menu (12-13): the game recolours the picked card as it opens, so the bands there are cut from a copy of the sheet's snapshot kept from the main
// menu: copies taken 16 frames apart into 2 rolling slots (0, 1); at each new held card (a hover, or the pick) the older rolling copy becomes slot 2, so in the
// mode's menu slot 2 is the sheet 16 to 32 frames before the pick
static int bot_band_freeze(bot_band_t *b, uint64_t f) {
    vtex *s = b->asgen ? b->asnap[b->al] : NULL; if (!s || f < b->fz_at + 45) return 0;   // (12-22: from 16: the machines flying over the picked card were in the copy)
    int n = b->fzn; vtex *z = b->afz[n];
    if (!z || z->fmt != s->fmt || z->w != s->w || z->h != s->h) {
        if (z) { b->afz[n] = NULL; vt_destroy(z); }
        tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 200 - 2 * (uint64_t)(b - g_bbd) - (uint64_t)n; x.d.target = NVN_TEXTURE_TARGET_2D;
        x.d.format = s->desc.format; x.d.width = s->w; x.d.height = s->h; x.d.depth = 1; x.d.levels = 1;
        z = vt_create(&x);
        if (!z || z->fmt != s->fmt || !(z->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(z->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            RED_ONCE(227, "[bot] bands: no image for the sheet's kept copy (vk%d %ux%u): no bands in a mode's own menu", s->fmt, s->w, s->h); if (z) vt_destroy(z); return 0; }
        b->afz[n] = z; LOG("[bot] bands: kept copy image %d %ux%u (a mode's own menu)", n, z->w, z->h); }
    VkCommandBuffer c = cb(); if (!c) return 0;
    VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){s->w, s->h, 1};
    cb_barrier(); vkCmdCopyImage(C->cb, s->img, VK_IMAGE_LAYOUT_GENERAL, z->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier();
    b->fz_at = f; b->fz_t[n] = f; b->fzn = n ^ 1; if (b->fzc < 2) b->fzc++; return 1;
}
static int bot_band_card_snap(bot_band_t *b, const vtex *p) {
    if (p->type != VK_IMAGE_TYPE_2D || p->aspect != VK_IMAGE_ASPECT_COLOR_BIT || p->samples != VK_SAMPLE_COUNT_1_BIT || !(p->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        RED_ONCE(225, "[bot] bands: the card sheet (vk%d %ux%u) cannot be copied: the bands as before", p->fmt, p->w, p->h); return 0; }
    uint32_t LH = b->lw && b->nh ? (uint32_t)(b->lbox[0][3] - b->lbox[0][1] + b->lbox[1][3] - b->lbox[1][1]) : 0;   // DM_BOT_BANDLESSON: its lettering, then its icon
    uint32_t W = b->qw, H0 = 4 * (b->kt + b->kb), H = H0 + 5 * b->nh + LH; int n = (b->al + 1) % 3; vtex *s = b->asnap[n];   // (DM_BOT_BANDNAME: 4 name cells, then a white one)
    if (!s || s->fmt != p->fmt || s->w != W || s->h != H) {
        if (s) { b->asnap[n] = NULL; vt_destroy(s); }
        tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 160 - 3 * (uint64_t)(b - g_bbd) - (uint64_t)n; x.d.target = NVN_TEXTURE_TARGET_2D;
        x.d.format = p->desc.format; x.d.width = W; x.d.height = H; x.d.depth = 1; x.d.levels = 1;
        s = vt_create(&x);
        if (!s || s->fmt != p->fmt || !(s->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(s->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            RED_ONCE(226, "[bot] bands: no image for the card sheet's snapshot (vk%d %ux%u: made as vk%d): the bands as before", p->fmt, W, H, s ? s->fmt : 0); if (s) vt_destroy(s); return 0; }
        b->asnap[n] = s; LOG("[bot] bands: card sheet snapshot image %d %ux%u vk%d", n, s->w, s->h, s->fmt); }
    VkCommandBuffer c = cb(); if (!c) return 0;   // (ends no pass: none is open at the present)
    VkImageCopy r[16]; memset(r, 0, sizeof r); int nr = 8; VkImageCopy lr2[2]; memset(lr2, 0, sizeof lr2);   // (8 slices, then up to 2 lifts a card)
    if (b->nh) {   // DM_BOT_BANDNAME: the snapshot white first (the cells' backgrounds, the white cell the erasing copies come from)
        cb_barrier(); VkClearColorValue w = {.float32 = {1, 1, 1, 1}}; VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(C->cb, s->img, VK_IMAGE_LAYOUT_GENERAL, &w, 1, &sr);
        for (int q = 0; q < 4; q++) { const int *nb = b->nbox[q], *db = b->dbox[q]; int cell = (int)(H0 + (uint32_t)q * b->nh), na = (int)b->nh - 24;   // the name, and its dots (DM_BOT_BANDNAME_DOTS)
            for (int j = 0; j < 1 + b->ndots[q]; j++) { const int *x = j ? db : nb; VkImageCopy *e = &r[nr++];
                e->srcSubresource = e->dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; e->extent = (VkExtent3D){(uint32_t)(x[2] - x[0]), (uint32_t)(x[3] - x[1]), 1};
                e->srcOffset = (VkOffset3D){(int32_t)((uint32_t)(q & 1) * b->qw) + x[0], (int32_t)((uint32_t)(q >> 1) * b->qh) + x[1], 0};
                e->dstOffset = (VkOffset3D){x[0], j ? cell + na + 2 : cell + na - (x[3] - x[1]), 0}; } } }
    for (int q = 0; q < 8; q++) { int card = q >> 1, top = !(q & 1); uint32_t h = top ? b->kt : b->kb;
        r[q].srcSubresource = r[q].dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r[q].extent = (VkExtent3D){b->qw, h, 1};
        r[q].srcOffset = (VkOffset3D){(int32_t)((uint32_t)(card & 1) * b->qw), (int32_t)((uint32_t)(card >> 1) * b->qh) + (top ? b->trow[card] : b->brow[card]), 0};
        r[q].dstOffset = (VkOffset3D){0, (int32_t)((uint32_t)card * (b->kt + b->kb) + (top ? 0 : b->kt)), 0}; }
    cb_barrier();   // after the game's writes to the sheet and the last reads of this snapshot (3 frames back; the clear above)
    vkCmdCopyImage(C->cb, p->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, (uint32_t)nr, r);
    vtex *lv = LH && b->lv && (b->lv->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) && b->lv->samples == VK_SAMPLE_COUNT_1_BIT && b->lv->fmt == p->fmt ? b->lv : NULL;
    if (lv) { int y = (int)(H0 + 5 * b->nh);   // DM_BOT_BANDLESSON: the tile's lettering and icon (its sheet as last drawn)
        for (int j = 0; j < 2; j++) { const int *x = b->lbox[j]; VkImageCopy *e = &lr2[j]; e->srcSubresource = e->dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            e->srcOffset = (VkOffset3D){x[0], x[1], 0}; e->dstOffset = (VkOffset3D){0, y, 0}; e->extent = (VkExtent3D){(uint32_t)(x[2] - x[0]), (uint32_t)(x[3] - x[1]), 1}; y += x[3] - x[1]; }
        vkCmdCopyImage(C->cb, lv->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, 2, lr2); }
    if (b->nh) {   // DM_BOT_BANDNAME: each slice's share of its card's dots box white again, from the white cell (the dots only: the names are keyed out by the shader, the art moving under them kept)
        VkImageCopy e[16]; int ne = 0;
        for (int q = 0; q < 8; q++) { int card = q >> 1, top = !(q & 1), r0 = top ? b->trow[card] : b->brow[card], r1 = r0 + (int)(top ? b->kt : b->kb);
            for (int j = 1; j < 2; j++) { const int *x = b->dbox[card]; int y0 = x[1] > r0 ? x[1] : r0, y1 = x[3] < r1 ? x[3] : r1; if (y1 <= y0) continue;
                VkImageCopy *c2 = &e[ne++]; c2->srcSubresource = c2->dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                c2->srcOffset = (VkOffset3D){x[0], (int32_t)(H0 + 4 * b->nh), 0}; c2->extent = (VkExtent3D){(uint32_t)(x[2] - x[0]), (uint32_t)(y1 - y0), 1};
                c2->dstOffset = (VkOffset3D){x[0], (int32_t)((uint32_t)card * (b->kt + b->kb) + (top ? 0 : b->kt)) + (y0 - r0), 0}; } }
        if (ne) { cb_barrier(); vkCmdCopyImage(C->cb, s->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, (uint32_t)ne, e); } }
    cb_barrier();   // before the next frame's writes to the sheet, and before the lower screen's read (a later submission)
    b->al = n; b->asgen++;
    return 1;
}
static float bot_still_now(uint64_t f);
static int bot_arrive(int cur, uint64_t f);
static vtex *bot_present(vkb_frame *ao, uint64_t *aser) {
    uint64_t now = atomic_load(&g_presents), f = now + 1; ao->still = bot_still_now(f);
    for (int i = 0; i < g_nbh; i++) if (g_bh[i].armed) { if (P.active) { g_bh[i].armed = 0; g_bh[i].img = NULL; } else bot_hold_end(&g_bh[i]); }   // DM_BOT_HOLD: no later draw ended it this frame
    if (B.log && B.nr && !(now % 300)) {
        char l[1024]; size_t o = 0; for (int i = 0; i < B.nr && o < sizeof l - 40; i++) o += (size_t)snprintf(l + o, sizeof l - o, " r%d %llu", i, (unsigned long long)B.r[i].n);
        LOG("[bot] draws taken (cumulative):%s; drawn below %llu, left out above %llu", l, (unsigned long long)B.made, (unsigned long long)B.moved); }
    if (B.probe) { int same = B.pn == B.ppn; for (int i = 0; same && i < B.pn; i++) { int fd = 0; for (int j = 0; j < B.ppn; j++) if (!strcmp(B.ps[i], B.pps[j]) && B.pc[i] == B.ppc[j]) { fd = 1; break; } same = fd; }
        if (!same) { char l[2200]; size_t o = 0; for (int i = 0; i < B.pn && o < sizeof l - 40; i++) o += (size_t)snprintf(l + o, sizeof l - o, " %s*%d", B.ps[i], B.pc[i]);
            LOG("[bot] probe present %llu t %lld ms: %d HUD draw kinds:%s", (unsigned long long)now, (long long)(now_ns() / 1000000), B.pn, l); }
        memcpy(B.pps, B.ps, sizeof B.ps); memcpy(B.ppc, B.pc, sizeof B.pc); B.ppn = B.pn; B.pn = 0; }
    int cur = -1; for (int i = 0; i < B.ns; i++) if (B.s[i].nt && B.s[i].seen == f) { cur = i; break; }   // this frame's screen; the next frame starts with it
    {   // DM_BOT_STAY=screen|screen (12-23): such a screen is left for one after it only once its signature is gone for two frames (the Checklist leaves its band out for one now and then: the vote's flashed)
        static int sg = -1; static uint64_t sm; int rg = atomic_load(&vkb_bot_regen); if (sg != rg && B.ns) { sg = rg; sm = 0; const char *e = getenv("DM_BOT_STAY"); char b[128]; snprintf(b, sizeof b, "%s", e ? e : "");
            for (char *sv = NULL, *t = strtok_r(b, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(t); if (i >= 0) sm |= 1ull << i; } }
        if (cur > B.scr && B.scr >= 0 && (sm >> B.scr & 1) && B.s[B.scr].seen + 1 >= f) cur = B.scr;
        if (cur < 0 && B.scr >= 0 && g_bot_unsure == f) cur = B.scr; }
    if (cur != B.scr || cur != B.scr_logged) bot_scr_set(cur, f);
    if (!vkb_bot_live && bot_watch()) return NULL;
    ao->skip = bot_arrive(cur, f);
    {   // DM_BOT_ART_BARS=screen:top,bottom,RRGGBB (12-13, the user: the title ): bars of the lower screen's px on that screen
        static int bs = -2, bt, bb; static unsigned bc; static char nm[24];
        if (bs == -2) { bs = -3; const char *e = getenv("DM_BOT_ART_BARS"); if (e && sscanf(e, " %23[^:]:%d,%d,%x", nm, &bt, &bb, &bc) == 4) bs = -1; }
        if (bs == -1 && B.ns) { bs = bot_scr_find(nm); LOG("[bot] bars: %d px top, %d px bottom (%06x) on %s%s", bt, bb, bc, nm, bs < 0 ? " (no such screen)" : ""); if (bs < 0) bs = -3; }   // (once the screens are read)
        ao->bars[0] = ao->bars[1] = 0; if (bs >= 0 && cur == bs) { ao->bars[0] = bt; ao->bars[1] = bb; ao->bars_rgb = bc; } }
    static int hk_init, hk_via; static uint64_t hk_mask; if (!hk_init && B.ns) { hk_init = 1; const char *e = getenv("DM_BOT_HOLD_KEEP"); char tmp[256]; snprintf(tmp, sizeof tmp, "%s", e ? e : "");
        for (char *sv = NULL, *t = strtok_r(tmp, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(t); if (i >= 0) hk_mask |= 1ull << i; else LOG("[RED] [bot] DM_BOT_HOLD_KEEP: no screen %s", t); }
        if (hk_mask) LOG("[bot] hold keep: held pictures kept through %s", e); }
    {   // DM_BOT_HOLD_DROP=from|from:to|to (12-24): a "to" screen right after a "from" one (loads between them not counted) drops the held cards: the Checklist's Attempt goes to another mode's
        // rider select, and that mode's menu then had the first mode's bars below
        static int dg = -1, last = -1; static uint64_t dfr, dto, pass; if (dg != atomic_load(&vkb_bot_regen) && B.ns) { dg = atomic_load(&vkb_bot_regen); dfr = dto = pass = 0; const char *e = getenv("DM_BOT_HOLD_DROP"); char tmp[200], *sv = NULL; snprintf(tmp, sizeof tmp, "%s", e ? e : ""); char *c = strchr(tmp, ':'); if (c) *c = 0;
            for (int s = 0; s < (c ? 2 : 0); s++) for (char *t = strtok_r(s ? c + 1 : tmp, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(t); if (i >= 0) *(s ? &dto : &dfr) |= 1ull << i; else LOG("[RED] [bot] DM_BOT_HOLD_DROP: no screen %s", t); }
            int l = bot_scr_find("rtload"); if (l >= 0) pass = 1ull << l; }
        if (cur >= 0 && cur != last && !(pass >> cur & 1)) { if (last >= 0 && (dfr >> last & 1) && (dto >> cur & 1)) for (int i = 0; i < g_nbh; i++) if (g_bh[i].held) { g_bh[i].held = 0; LOG("[bot] hold: card dropped, %s straight from %s", B.s[cur].name, B.s[last].name); } last = cur; } }
    if (cur >= 0) hk_via = (int)(hk_mask >> cur & 1); int hk_now = hk_via && (cur < 0 || (hk_mask >> cur & 1));   // a kept screen, and the blank frames after it
    for (int i = 0; i < g_nbh; i++) if (g_bh[i].held && g_bh[i].scr != cur && !hk_now) { g_bh[i].held = 0; LOG("[bot] hold: card on %s dropped (screen %s)", B.s[g_bh[i].scr].name, cur >= 0 ? B.s[cur].name : "none"); }   // a later visit starts fresh
    *aser = 0;
    const bot_snap_t *sq = NULL;   // DM_BOT_SNAP<n>: the kept backdrop (the copy finished last; the other is being written), before any art
    for (int i = 0; i < (g_nsnap > 0 ? g_nsnap : 0) && cur >= 0; i++) if (g_snap[i].at && (!sq || g_snap[i].at > sq->at) && g_snap[i].s[g_snap[i].cur] && bot_snap_here(&g_snap[i], cur)) sq = &g_snap[i];
    if (sq) {
        vtex *v = sq->s[sq->cur]; ao->art = v->img; ao->afmt = v->fmt; ao->aw = v->w; ao->ah = v->h; ao->arect[0] = ao->arect[1] = 0; ao->arect[2] = (int)v->w; ao->arect[3] = (int)v->h;
        if (sq->rect[2] > 0 && sq->rect[3] > 0) for (int q = 0; q < 4; q++) ao->arect[q] = (int)((int64_t)sq->rect[q] * (q & 1 ? (int)v->h : (int)v->w) / (q & 1 ? 720 : 1280));   // (given for a 1280x720 scene; 12-22: the scene is 960x540 since 12-18, and the rectangle lay outside it: black)
        ao->aflip = g_origin_ll; ao->alive = 1; ao->alight = (float)sq->light; ao->agen = 0x5A5A000000000000ull + (uint64_t)(sq - g_snap); *aser = v->serial; }   // (one gen per entry: both images, copied every frame)
    else
    for (int i = 0; i < (mp_live() ? 0 : B.na); i++) { bot_art *a = &B.a[i];   // the background: the first art of this screen (or of any) seen this frame
        if (a->scr >= 0 && (cur < 0 || !(a->smask >> cur & 1))) continue;
        if (a->isrgb) { if (a->scr < 0 && cur >= 0) continue; ao->argb = a->rgb; ao->has_argb = 1; break; }
        if (a->pic) { if (a->scr < 0 && cur >= 0) continue; ao->apic = a->pic; ao->alv = a->lv; ao->alight = a->light; for (int q = 0; q < 4; q++) ao->arect[q] = (int)a->rect[q]; memcpy(ao->aroad, a->road, sizeof a->road); break; }   // a colour: for its own screen (a "*" colour: when no screen is up)
        vtex *v = a->v; if (!v || a->at != f) continue;
        if (!(v->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || v->samples != VK_SAMPLE_COUNT_1_BIT || v->type != VK_IMAGE_TYPE_2D) {
            RED_ONCE(191, "[bot] art %d: its image (vk%d %ux%u) cannot be copied (no transfer source, or not a plain 2D image)", i, v->fmt, v->w, v->h); continue; }
        ao->art = v->img; ao->afmt = v->fmt; ao->aw = v->w; ao->ah = v->h;
        if (a->hasrect) { for (int q = 0; q < 4; q++) ao->arect[q] = (int)a->rect[q]; }   // (clamped to the image by the front end)
        else { ao->arect[0] = ao->arect[1] = 0; ao->arect[2] = (int)v->w; ao->arect[3] = (int)v->h; }   // the whole image (this else was inside the comment above until 12-12: art with no rect, the title's backdrop, was never shown)
        ao->aflip = a->src < 0 && g_origin_ll;   // a render target is stored bottom up (shown flipped), as the game's picture is
        ao->alive = a->src < 0 || v->gpu_w; ao->alight = a->light; if (a->mir) { ao->apic = a->mir == 2 ? 4 : 3; ao->alv = a->lv; }   // 1: mirrored and blurred; 2: fitted whole over its own blur (front_bot.inc bc_draw)
        ao->agen = v->serial * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)v->img ^ (uint64_t)i << 56 ^ v->stamp * 0xC2B2AE3D27D4EB4Full;   // stamp: its storage uploaded again
        *aser = v->serial;   // (also inside the comment until 12-12)
        break; }
    for (int i = 0; i < g_nbbd && ao->art && ao->apic == 4; i++) { bot_band_t *b = &g_bbd[i]; if (b->scr != cur) continue;   // DM_BOT_BANDS: the fitted art's bands (else its blur)
        bot_hold_t *h = NULL; for (int j = 0; j < g_nbh; j++) if (g_bh[j].key == b->hold) h = &g_bh[j];
        vtex *c = h && h->held && h->scr == cur ? h->s : NULL, *p = b->v && b->at + 4 >= f ? b->v : NULL;   // (the caption held 4 frames: a frame without the desk's draw keeps the bands)
        int sub = !p && b->sgen && b->at + 8 < f;   // (12-22: not only while the desk's sheet lives: its image is let go during a visit to a lobby, and the bands were gone after it)   // 12-13, the user: : a mode's own menu
        if (!c || (!p && !sub)) break;                       // (same screen, the main menu's desk no longer drawn): the last bands, without the names
        if ((p && (!(p->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || p->samples != VK_SAMPLE_COUNT_1_BIT)) || !(c->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
            RED_ONCE(223, "[bot] bands %d: the caption (vk%d %ux%u) or the card cannot be copied: the blur instead", i, p->fmt, p->w, p->h); break; }
        if (p && b->at == f && bot_band_snap(b, p)) { flush(); rec_drain(); }   // this frame's caption, on the queue before the frame is handed over (mtl_present flushed before us)
        vtex *s = b->sgen ? b->snap[b->sl] : NULL; if (!s) break;   // (a frame without the desk's draw: the last snapshot, as it was)
        vkb_bands *o = &ao->bands; o->card = c->img; o->cfmt = c->fmt; o->cw = c->w; o->ch = c->h; o->cser = c->serial; o->cgen = h->snaps * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)c->img;
        o->cap = s->img; o->pfmt = s->fmt; o->pw = s->w; o->ph = s->h; o->pser = s->serial; o->prect[0] = o->prect[1] = 0; o->prect[2] = (int)s->w; o->prect[3] = (int)s->h;
        o->pgen = b->sgen * 4 + (uint64_t)b->sl + 1; o->sub = (uint32_t)sub;
        o->hvh = g_nbhv && b->nh ? 160u : 0u; o->hv = 0;   // DM_BOT_HOVER: the hovered option's name (its strip's rows under the cells)
        if (!sub && g_bhv_at + 2 < now) g_bhv_cur = -1;   // (the main menu: a hover is a mode's own menu's; one matched in the last frames kept: the game draws the description
                                                          // only while it animates in, the menu's opening still on the main menu's frames)
        else if (g_bhv_cur >= 0 && g_bhv_cur < g_nbhv) { o->hv = 1 + g_bhv_cur; memcpy(o->hrect, g_bhv[g_bhv_cur].rect, sizeof o->hrect); }
        o->flip = b->flip >= 0 ? b->flip : g_origin_ll; o->kc = b->kc / 100.f; o->kp = b->kp / 100.f;
        vtex *a = b->card && b->av && b->aat + 4 >= f ? b->av : NULL;   // DM_BOT_BANDCARD: the card sheet (held 4 frames, as the caption)
        if (a && b->aat == f && bot_band_card_snap(b, a)) { flush(); rec_drain(); }
        if (b->card && !sub && p && h->snaps != b->hsn) { b->hsn = h->snaps;   // a new held card: the older rolling copy kept (slot 2)
            if (b->fzc == 2) { int o = b->fzn; vtex *t = b->afz[2]; b->afz[2] = b->afz[o]; b->afz[o] = t; b->fz_t[2] = b->fz_t[o]; b->fz_t[o] = 0; if (!t) b->fzc = 1, b->fzn = o; } }
        if (b->card && !sub && p && bot_band_freeze(b, f)) { flush(); rec_drain(); }
        vtex *as = b->card && b->asgen ? b->asnap[b->al] : NULL;   // (a frame without the sheet's draw: the last snapshot; none yet: the bands as before)
        if (sub) as = b->card ? b->afz[2] : NULL;   // (a mode's own menu: the copy kept at the pick)
        if (sub && !as) break;
        if (as) { o->atl = as->img; o->afmt = as->fmt; o->aw = as->w; o->ah = 4 * (b->kt + b->kb); o->nh = b->nh; o->atlh = as->h; o->lrow = o->ltw = o->lth = o->liw = o->lih = 0;
            for (int q = 0; q < 4; q++) o->hcx[q] = as->w ? (float)(b->nbox[q][0] + b->nbox[q][2]) * .5f / (float)as->w : .5f;   // (DM_BOT_HOVER: each card's name's centre across it)
            if (b->lw && b->lv && as->h > 4 * (b->kt + b->kb) + 5 * b->nh) { o->lrow = 4 * (b->kt + b->kb) + 5 * b->nh; o->ltw = (uint32_t)(b->lbox[0][2] - b->lbox[0][0]); o->lth = (uint32_t)(b->lbox[0][3] - b->lbox[0][1]);
                o->liw = (uint32_t)(b->lbox[1][2] - b->lbox[1][0]); o->lih = (uint32_t)(b->lbox[1][3] - b->lbox[1][1]); } o->aser = as->serial; o->agen = sub ? (1ull << 62) + as->serial * 0x9E3779B97F4A7C15ull + b->fz_t[2] : b->asgen * 4 + (uint64_t)b->al + 1; o->kt = b->kt; o->kb = b->kb; o->fx = b->fx; memcpy(o->kfill, b->kfill, sizeof o->kfill); }
        break; }
    int shown = B.anchored || !B.anchor_mask; B.anchored = 0;
    if (!B.used) return NULL;
    if (!shown) { B.used = 0; return NULL; }   // none of the anchor pieces this frame (a results screen over the HUD): the background only; this image is cleared before its next use
    vtex *v = B.im[B.cur];
    B.used = 0; B.cur = (B.cur + 1) % 3;
    return v;
}
// ---- Shaders that read the pixel's position (gl_FragCoord): the map's round mask is looked up by it in a target-sized image ----
// Drawn below, a pixel's position is the lower screen's: the variant made here maps it back (FragCoord * k + o) to where that pixel is in the game's target, so
// the lookups land where the game put them. One variant per shader and group, in its own pipeline (pipe_key.bot); constants baked in
static int bot_fc_uses(vshader *s) {   // the shader declares BuiltIn FragCoord (cached on the shader's key)
    static struct { const vshader *s; int r; } c[128]; static int nc; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nc; i++) if (c[i].s == s) { int r = c[i].r; pthread_mutex_unlock(&mu); return r; }
    char p[700]; snprintf(p, sizeof p, "%s/%s.spv", g_spv_dir, s->key); size_t n = 0; uint32_t *w = spv_read(p, &n); int r = 0;
    for (size_t i = 5; w && i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (!wc || i + wc > n) break;
        if (op == 71 && wc >= 4 && w[i + 2] == 11 && w[i + 3] == 15) r = 1; i += wc; }
    free(w);
    if (nc < 128) { c[nc].s = s; c[nc++].r = r; }
    pthread_mutex_unlock(&mu); return r;
}
// the rewrite: FragCoord read through a private copy, set at the entry point's start to FragCoord * (kx, ky, 1, 1) + (ox, oy, 0, 0). 0: not done (left as it was)
static size_t spv_fc(const uint32_t *w, size_t n, float kx, float ky, float ox, float oy, uint32_t **out) {
    uint32_t V = 0, PT = 0, T = 0, F = 0, ep = 0, fn = 0; size_t epo = 0, ff = 0;
    for (size_t i = 5; i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (!wc || i + wc > n) return 0;
        if (op == 71 && wc >= 4 && w[i + 2] == 11 && w[i + 3] == 15) V = w[i + 1];
        if (op == 15 && !epo) { epo = i; ep = w[i + 2]; }
        if (op == 54 && !ff) ff = i;
        i += wc; }
    if (!V || !epo || !ff) return 0;
    for (size_t i = 5; i < ff;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (op == 59 && w[i + 2] == V) PT = w[i + 1]; i += wc; }
    for (size_t i = 5; i < ff;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (op == 32 && w[i + 1] == PT) T = w[i + 3]; i += wc; }
    for (size_t i = 5; i < ff;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (op == 23 && w[i + 1] == T && w[i + 3] == 4) F = w[i + 2]; i += wc; }
    if (!PT || !T || !F) return 0;
    for (size_t i = ff; i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;   // a use this rewrite does not follow: left as it was
        if (op != 61 && op != 65 && op != 66 && op != 71) for (uint32_t j = 1; j < wc; j++) if (w[i + j] == V && (op == 57 || op == 63 || op == 67)) return 0;
        i += wc; }
    uint32_t b = w[3], fK0 = b, fK1 = b + 1, fO0 = b + 2, fO1 = b + 3, f1 = b + 4, f0 = b + 5, cK = b + 6, cO = b + 7, PPT = b + 8, PPF = b + 9, P = b + 10, tL = b + 11, tM = b + 12, tA = b + 13;
    uint32_t *o = malloc((n + 80) * 4); if (!o) return 0; size_t k = 0;
    int v14 = w[1] >= 0x10400;
    #define FC_F(id, val) do { float f_ = (val); uint32_t u_; memcpy(&u_, &f_, 4); o[k++] = (4u << 16) | 43; o[k++] = F; o[k++] = (id); o[k++] = u_; } while (0)
    for (size_t i = 0; i < 5; i++) o[k++] = w[i];
    o[3] = b + 14;
    int infn = 0, inep = 0, initdone = 0;
    for (size_t i = 5; i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;
        if (i == ff) {   // the declarations, before the first function
            FC_F(fK0, kx); FC_F(fK1, ky); FC_F(fO0, ox); FC_F(fO1, oy); FC_F(f1, 1.f); FC_F(f0, 0.f);
            o[k++] = (7u << 16) | 44; o[k++] = T; o[k++] = cK; o[k++] = fK0; o[k++] = fK1; o[k++] = f1; o[k++] = f1;
            o[k++] = (7u << 16) | 44; o[k++] = T; o[k++] = cO; o[k++] = fO0; o[k++] = fO1; o[k++] = f0; o[k++] = f0;
            o[k++] = (4u << 16) | 32; o[k++] = PPT; o[k++] = 6; o[k++] = T;
            o[k++] = (4u << 16) | 32; o[k++] = PPF; o[k++] = 6; o[k++] = F;
            o[k++] = (4u << 16) | 59; o[k++] = PPT; o[k++] = P; o[k++] = 6;
        }
        if (op == 54) { infn = 1; inep = w[i + 2] == ep; }
        if (i == epo && v14) { o[k++] = ((wc + 1) << 16) | op; for (uint32_t j = 1; j < wc; j++) o[k++] = w[i + j]; o[k++] = P; i += wc; continue; }
        if (inep && !initdone && infn && op != 54 && op != 55 && op != 248 && op != 59 && op != 8 && op != 317) {   // the entry's first instruction past its labels and variables
            o[k++] = (4u << 16) | 61; o[k++] = T; o[k++] = tL; o[k++] = V;
            o[k++] = (5u << 16) | 133; o[k++] = T; o[k++] = tM; o[k++] = tL; o[k++] = cK;
            o[k++] = (5u << 16) | 129; o[k++] = T; o[k++] = tA; o[k++] = tM; o[k++] = cO;
            o[k++] = (3u << 16) | 62; o[k++] = P; o[k++] = tA;
            initdone = 1; }
        size_t at = k; for (uint32_t j = 0; j < wc; j++) o[k++] = w[i + j];
        if (infn && op == 61 && o[at + 3] == V) o[at + 3] = P;
        if (infn && (op == 65 || op == 66) && o[at + 3] == V) { o[at + 3] = P; o[at + 1] = PPF; }
        i += wc; }
    #undef FC_F
    if (!initdone) { free(o); return 0; }
    *out = o; return k;
}
// DM_BOT_MASK_OPEN for a shader that reads its mask at a varying (DM_BOT_MASK_FIRST=fs: a race's map): its first texture read at (0.5, 0.5) always, the mask's middle. 0: not done
static size_t spv_mask_mid(const uint32_t *w, size_t n, uint32_t **out) {
    uint32_t tf = 0, tv = 0, id = w[3]; size_t fn = 0, sm = 0;
    for (size_t i = 5; i < n && (w[i] >> 16); i += w[i] >> 16) { uint32_t op = w[i] & 0xffff;
        if (op == 22 && w[i + 2] == 32) tf = w[i + 1]; if (op == 23 && w[i + 2] == tf && w[i + 3] == 2) tv = w[i + 1];
        if (op == 54 && !fn) fn = i; if (op == 87) { sm = i; break; } }
    if (!tf || !tv || !fn || !sm) return 0;
    uint32_t *o = malloc((n + 9) * 4); if (!o) return 0; const uint32_t a[9] = {4u << 16 | 43, tf, id, 0x3f000000u, 5u << 16 | 44, tv, id + 1, id, id};
    memcpy(o, w, fn * 4); memcpy(o + fn, a, sizeof a); memcpy(o + fn + 9, w + fn, (n - fn) * 4); o[3] = id + 2; o[sm + 9 + 4] = id + 1; *out = o; return n + 9;
}
static pthread_mutex_t g_bfc_mu = PTHREAD_MUTEX_INITIALIZER;
static lmod *bot_fc_mod(const pipe_key *k, vshader *s, int alpha) {
    int g = (k->bot & 255) - 1, fv = k->bot >> 8; if (g < 0 || g >= BOT_NG) return NULL;
    const vshader *pv = pipe_ps_prev(k); uint32_t miss = pv ? s->io_in & ~pv->io_out : 0;
    static struct { vshader *s; int g, fv, alpha; uint32_t miss; lmod *m; } c[1024]; static int nc;   // (12-22: from 128: past it each new pipeline made its module again)
    pthread_mutex_lock(&g_bfc_mu);
    for (int i = 0; i < nc; i++) if (c[i].s == s && c[i].g == g && c[i].fv == fv && c[i].alpha == alpha && c[i].miss == miss) { lmod *m = c[i].m; pthread_mutex_unlock(&g_bfc_mu); return m; }
    const float *a = fv ? g_ftv[fv - 1].r : B.src[g], *d = fv ? g_ftv[fv - 1].r + 4 : B.dst[g]; float sx = d[2] / a[2], sy = d[3] / a[3];
    float ay = g_origin_ll ? (float)B.th - a[1] - a[3] : a[1], by = g_origin_ll ? (float)vkb_bot_h - d[1] - d[3] : d[1];
    char p[700]; snprintf(p, sizeof p, "%s/%s.spv", g_spv_dir, s->key); size_t n = 0;
    t_lm_hp = sh_hp(s); uint32_t *code = lm_code(p, miss, alpha, 0, 0, NULL, s->bmap, 0, NULL, &n); t_lm_hp = NULL;
    uint32_t *fc = NULL; size_t fn = code ? (UN.open[g] ? spv_fc(code, n, 0.f, 0.f, UN.at[g][0], g_origin_ll ? (float)B.th - UN.at[g][1] : UN.at[g][1], &fc) : spv_fc(code, n, 1.f / sx, 1.f / sy, a[0] - d[0] / sx, ay - by / sy, &fc)) : 0;   // (DM_BOT_MASK_OPEN: always the mask's middle)
    { const char *mf = getenv("DM_BOT_MASK_FIRST"); uint32_t *o2 = NULL; size_t n2 = fn && UN.open[g] && mf && strlen(mf) >= 8 && !strncmp(s->key, mf, 8) ? spv_mask_mid(fc, fn, &o2) : 0; if (n2) { free(fc); fc = o2; fn = n2; } }
    lmod *m = NULL;
    if (fn) { VkShaderModule vm = lm_create(fc, fn, "lower screen FragCoord variant"); size_t pl = strlen(p) + 1;
        if (vm && (m = calloc(1, sizeof *m + pl))) { memcpy(m->path, p, pl); m->miss = miss; m->alpha = alpha; m->bm = s->bmap; m->hp = sh_hp(s); atomic_store(&m->m, vm); } }
    LOG("%s[bot] fragment shader %s, group %d: %s", m ? "" : "[RED] ", s->key, g, m ? "its pixel position mapped back to the game's target" : "no FragCoord variant (drawn with the lower screen's positions)");
    const char *dd = getenv("DM_DUMP_DIR"); if (fn && dd) { char q[700]; snprintf(q, sizeof q, "%s/botfc_%.16s_%d.spv", dd, s->key, g); FILE *f = fopen(q, "wb"); if (f) { fwrite(fc, 4, fn, f); fclose(f); } }
    free(code); free(fc);
    if (nc < 1024) { c[nc].s = s; c[nc].g = g; c[nc].fv = fv; c[nc].alpha = alpha; c[nc].miss = miss; c[nc++].m = m; }
    pthread_mutex_unlock(&g_bfc_mu); return m;
}

// DM_BOT_POKE (above): from stage_set, for a fragment shader's read-only storage buffer; 1: bound here (b, ao)
static int bot_poke_bind(const char *key, int binding, uint64_t addr, size_t n, VkBuffer *b, VkDeviceSize *ao) {
    if (!g_nbpk || B.scr < 0) return 0;
    int hit = 0;
    for (int i = 0; i < g_nbpk; i++) { bot_poke_t *q = &g_bpk[i];
        if (q->scr != B.scr || q->binding != binding || strncmp(key, q->fs, strlen(q->fs))) continue;
        if (q->watch) { size_t nw = n / 4 < 96 ? n / 4 : 96; const uint32_t *w = (const uint32_t *)(uintptr_t)addr; uint64_t h = 1469598103934665603ull ^ addr;
            for (size_t j = 0; j < nw; j++) h = (h ^ w[j]) * 1099511628211ull;
            int e = -1; for (int j = 0; j < 4; j++) if (q->wa[j] == addr) { e = j; break; }   // this buffer's own last value (buffers taken in turn each keep theirs)
            if (e < 0) { e = q->wn++ & 3; q->wa[e] = addr; q->wh[e] = 0; }
            if (h != q->wh[e] && q->nlog < g_bpk_cap) { q->wh[e] = h; q->nlog++; char t[96 * 14 + 8]; size_t o = 0;
                for (size_t j = 0; j < nw && o + 16 < sizeof t; j++) { float f; memcpy(&f, &w[j], 4); o += (size_t)snprintf(t + o, sizeof t - o, " %g", (double)f); }
                LOG("[bot] poke watch %s b%d %#llx (%zu bytes) frame %llu:%s", q->fs, binding, (unsigned long long)addr, n, (unsigned long long)atomic_load(&g_presents), t); }
            continue; }
        if (q->off + 4 <= n) hit = 1; }
    if (!hit) return 0;
    uint8_t *d = ar_alloc((n + 15) & ~(size_t)15, b, ao); if (!d) return 0;
    memcpy(d, (const void *)(uintptr_t)addr, n);
    for (int i = 0; i < g_nbpk; i++) { const bot_poke_t *q = &g_bpk[i];
        if (!q->watch && q->scr == B.scr && q->binding == binding && !strncmp(key, q->fs, strlen(q->fs)) && q->off + 4 <= n) memcpy(d + q->off, &q->v, 4); }
    return 1;
}

// DM_BOT_HOVER (above): a draw of the game's (not drawn below) after its stages are set: its vertex shader's storage buffer of slot DM_BOT_HOVER_SLOT (g_vsb_*) hashed when its
// fragment shader is a hover's (or DM_BOT_HOVER_LOG's)
static void bot_hover_draw(const char *fk, uint32_t inst) {
    if (!fk || !g_vsb_addr || !g_vsb_n) return;
    int lg = g_bhv_logfs[0] && !strncmp(fk, g_bhv_logfs, strlen(g_bhv_logfs)), want = lg;
    for (int i = 0; i < g_nbhv && !want; i++) if (!strncmp(fk, g_bhv[i].fs, strlen(g_bhv[i].fs))) want = 1;
    if (!want) return;
    size_t n = g_vsb_n < 65536 ? g_vsb_n : 65536; const uint8_t *p = (const uint8_t *)(uintptr_t)g_vsb_addr; uint64_t h = 1469598103934665603ull;
    if (g_bhv_nwd) { size_t st = (size_t)g_bhv_wd[0];   // DM_BOT_HOVER_WORDS: those words of each record
        for (size_t r = 0; r + st <= n; r += st) for (int q = 1; q <= g_bhv_nwd; q++) for (size_t j = 0; j < 4; j++) h = (h ^ p[r + 4u * (size_t)g_bhv_wd[q] + j]) * 1099511628211ull; }
    else for (size_t j = 0; j < n; j++) h = (h ^ p[j]) * 1099511628211ull;
    for (int i = 0; i < g_nbhv; i++) if (g_bhv[i].hash == h && !strncmp(fk, g_bhv[i].fs, strlen(g_bhv[i].fs))) {
        if (g_bhv_cur != i) LOG("[bot] hover: option %d (frame %llu)", i, (unsigned long long)atomic_load(&g_presents)); g_bhv_cur = i; g_bhv_at = atomic_load(&g_presents); break; }
    if (lg && g_bhv_nlog < 600) { int seen = 0; for (int j = 0; j < 64; j++) if (g_bhv_seen[j] == h) { seen = 1; break; }
        if (!seen) { g_bhv_seen[g_bhv_nlog & 63] = h; g_bhv_nlog++;
            LOG("[bot] hover log: %s inst %u, %zu bytes, hash %016llx (frame %llu)", fk, inst, g_vsb_n, (unsigned long long)h, (unsigned long long)atomic_load(&g_presents));
            for (size_t r = 0; r < 3 && (r + 1) * 224 <= n; r++) { char t[56 * 14 + 8]; size_t o = 0; const float *w = (const float *)(const void *)(p + r * 224);
                for (int j = 0; j < 56 && o + 16 < sizeof t; j++) o += (size_t)snprintf(t + o, sizeof t - o, " %g", (double)w[j]);
                LOG("[bot] hover log:   record %zu:%s", r, t); } } }
}

// ---- DM_BOT_SNAP<n>=screen,screen,...:fs/fs/...[:light[:x,y,w,h[:t|l]]]   (n 0..3; 12-13, the user: 
//): on the first screen listed, at the frame's first
// draw with one of those fragment shaders, a B10G11R11 image is copied into an image of its own: the draw's target as it stands (the scene's backdrop before the
// rider's model is drawn), or with t its first B10G11R11 texture (the finished scene, read by a later pass); on every screen listed it is the lower screen's background
// (art, covering it, its linear colour encoded), at light percent, the rectangle x,y,w,h of it only. Two images in turn: the composite shows the one finished, never the
// one the next frame is writing). With l: the frame's last B10G11R11 scene target as it stands at that draw (the pickers: the upscaler's finished picture) (12-13, the user: )
static void bot_snap_init(void) {
    g_nsnap = 0;
    for (int n = 0; n < 4; n++) { char k[16]; snprintf(k, sizeof k, "DM_BOT_SNAP%d", n); const char *e = getenv(k); if (!e || !*e) continue;
        bot_snap_t *q = &g_snap[g_nsnap]; memset(q, 0, sizeof *q); char sl[160], fl[120], tf[4] = ""; int lt = 100;
        if (sscanf(e, " %159[^:]:%119[^:]:%d:%d,%d,%d,%d:%3s", sl, fl, &lt, &q->rect[0], &q->rect[1], &q->rect[2], &q->rect[3], tf) < 2) { LOG("[RED] [bot] %s not understood", k); continue; }
        q->light = lt; q->tex = tf[0] == 't'; q->last = tf[0] == 'l';
        for (char *t = strtok(sl, ","); t && q->n < 8; t = strtok(NULL, ",")) { int i = bot_scr_find(t); if (i >= 0) q->scr[q->n++] = i; else LOG("[RED] [bot] snap %d: no screen %s", n, t); }
        for (char *t = strtok(fl, "/"); t && q->nfs < 6; t = strtok(NULL, "/")) snprintf(q->fs[q->nfs++], 17, "%s", t);
        if (!q->n || !q->nfs) continue;
        LOG("[bot] snap %d: taken on %s at %d shader(s) (%s), shown on %d screen(s) at %d%% light", n, B.s[q->scr[0]].name, q->nfs, q->tex ? "the texture it reads" : q->last ? "the frame's last scene target, as it stands" : "its target before it", q->n, lt);
        g_nsnap++; }
}
// vk_draw_, a game draw (its pass prepared): 1 when the pass was ended for the copy (the caller prepares it again)
static int bot_snap_draw(const pipe_key *k) {
    if (g_nsnap < 0) { if (!B.ns) return 0; bot_snap_init(); }
    if (!g_nsnap || B.scr < 0 || P.bot) return 0;
    uint64_t f = atomic_load(&g_presents) + 1;
    { vtex *c0 = P.cv[0]; if (c0 && c0->fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && c0->w >= 640 && c0->type == VK_IMAGE_TYPE_2D && !P.clv[0] && !P.cly[0]) { g_snap_last = c0; g_snap_last_f = f; } }
    // DM_BOT_SNAP_WAIT=frames (12-14, rider select's entry: the backdrop taken while the game faded up from black dipped the lower screen dark for 6 frames):
    // after a gap of 5+ frames of no screen, no backdrop is taken for that many frames (the art falls to the next entry meanwhile)
    static int wait = -1; if (wait < 0) { const char *e = getenv("DM_BOT_SNAP_WAIT"); wait = e ? atoi(e) : 0; if (wait < 0) wait = 0; }
    if (wait && B.scr_gap >= 5 && f < B.scr_at + (uint64_t)wait) return 0;
    for (int i = 0; i < g_nsnap; i++) { bot_snap_t *q = &g_snap[i];
        if (B.scr != q->scr[0] || q->at == f) continue;
        int m = 0; for (int j = 0; j < q->nfs && !m; j++) m = bot_fs_is(k, q->fs[j]); if (!m) continue;
        vtex *t = NULL;
        if (q->tex) { const tc_stage *ts = k->sh[1] && g_tc[1].s == k->sh[1] ? &g_tc[1] : NULL;
            for (int j = 0; ts && j < ts->n && !t; j++) { vtex *v = ts->e[j].v; if (v && v->fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && v->type == VK_IMAGE_TYPE_2D && v->w >= 640) t = v; } }   // (the scene, not a bloom level)
        else if (q->last) t = g_snap_last_f == f ? g_snap_last : NULL;   // (the upscaler writes it back finished outside the draws: read at the HUD's first draw)
        else if (!P.clv[0] && !P.cly[0]) t = P.cv[0];
        if (!t || t->fmt != VK_FORMAT_B10G11R11_UFLOAT_PACK32 || t->type != VK_IMAGE_TYPE_2D || t->samples != VK_SAMPLE_COUNT_1_BIT) {
            static int said[4]; if (said[i] < 3) { said[i]++; const tc_stage *ts = k->sh[1] && g_tc[1].s == k->sh[1] ? &g_tc[1] : NULL; char l[300]; size_t o = 0;
                for (int j = 0; ts && j < ts->n && o < sizeof l - 40; j++) { const vtex *v = ts->e[j].v; o += (size_t)snprintf(l + o, sizeof l - o, " %ux%u vk%d", v ? v->w : 0, v ? v->h : 0, v ? v->fmt : 0); }
                LOG("[RED] [bot] snap %d: its shader drawn on %s but no image to take (%s; textures:%s; target vk%d)", i, B.s[B.scr].name, q->tex ? "texture" : "target", ts ? l : " not staged", P.cv[0] ? P.cv[0]->fmt : 0); }
            continue; }
        if (!(t->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) { RED_ONCE(224, "[bot] snap: the image (vk%d %ux%u) cannot be copied", t->fmt, t->w, t->h); continue; }
        int w = q->at ? 1 - q->cur : q->cur;   // the one not shown
        vtex *s = q->s[w];
        if (!s || s->w != t->w || s->h != t->h || s->fmt != t->fmt) {
            if (s) { q->s[w] = NULL; vt_destroy(s); }
            tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 130 - 2 * (uint64_t)i - (uint64_t)w; x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = t->desc.format;
            x.d.width = t->w; x.d.height = t->h; x.d.depth = 1; x.d.levels = 1;
            s = vt_create(&x);
            if (!s || s->fmt != t->fmt || (s->usage & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) != (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
                RED_ONCE(225, "[bot] snap: no image (vk%d %ux%u: made as vk%d)", t->fmt, t->w, t->h, s ? s->fmt : 0); if (s) vt_destroy(s); continue; }
            q->s[w] = s; LOG("[bot] snap %d: image %d %ux%u vk%d", i, w, s->w, s->h, s->fmt); }
        int was = P.active; rp_end();
        VkCommandBuffer c = cb(); if (!c) return was;
        VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){t->w, t->h, 1};
        cb_barrier(); vkCmdCopyImage(C->cb, t->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier();
        if (!q->at || q->at + 30 < f) LOG("[bot] snap %d: the backdrop taken on %s (%ux%u)", i, B.s[B.scr].name, t->w, t->h);
        q->at = f; q->cur = w;
        return was; }
    return 0;
}

// ---- DM_BOT_KEEP: a picture of one screen kept above on others ----
// DM_BOT_KEEP=from:fs,tw,th:to|to...[:fade[:x,y,w,h]]   (12-14, the user on Road Trip's Save Select, its menus moved below: 
//) the draw on screen "from" with fragment shader fs whose first texture is tw x th (the logo) is kept: its texture
// copied into an image of our own, and its rectangle (its vertices, or x,y,w,h in 1920x1080 pixels from the top left as shown). On the "to" screens it is drawn
// again into the game's UI target just before the frame's present draw (DM_BOT_KEEP_PRESENT, its fragment shader, default ff64148f, reads that target), blended by
// its alpha, fading in over fade frames (default 8) when the screen before had it not. A pass of our own (render pass, pipeline, bot_keep.vert / .frag)
static const uint32_t g_keep_vs[] = {
#include "shaders/bot_keep_vert.inc"
};
static const uint32_t g_keep_fs[] = {
#include "shaders/bot_keep_frag.inc"
};
static struct { int init, on, from, fade, fixed; uint32_t tw, th, to; char fs[17], pfs[17]; float box[4], hbox[4];
    vtex *src; uint64_t src_ser, src_f, held_src; vtex *held; int has, shown; uint64_t last_f;
    VkRenderPass rp; VkFormat rpfmt; VkPipeline pipe; VkPipelineLayout pl; VkDescriptorSetLayout dsl; VkDescriptorPool dp; VkDescriptorSet ds; VkSampler smp; VkImageView hv;
    VkShaderModule vs, fsm; VkImageView tv; VkFramebuffer fb; uint64_t t_ser; uint32_t tw_, th_; } K;
static void bot_keep_init(void) {
    K.init = 1; const char *e = getenv("DM_BOT_KEEP"); if (!e || !*e) return;
    char fr[24] = "", fs[17] = "", to[120] = ""; int n = 0, fd = 8, x = 0, y = 0, w = 0, h = 0;
    if (sscanf(e, " %23[^:]:%16[^,],%u,%u:%119[^:]%n", fr, fs, &K.tw, &K.th, to, &n) < 5) { LOG("[RED] [bot] DM_BOT_KEEP=\"%s\" not understood (from:fs,tw,th:to|to[:fade[:x,y,w,h]])", e); return; }
    if (e[n] == ':') { int m = sscanf(e + n + 1, "%d:%d,%d,%d,%d", &fd, &x, &y, &w, &h); if (m >= 5 && w > 0 && h > 0) { K.fixed = 1; K.hbox[0] = (float)x; K.hbox[1] = (float)y; K.hbox[2] = (float)(x + w); K.hbox[3] = (float)(y + h); } }
    K.fade = fd > 0 ? fd : 1; K.from = bot_scr_find(fr); snprintf(K.fs, sizeof K.fs, "%s", fs);
    const char *pe = getenv("DM_BOT_KEEP_PRESENT"); snprintf(K.pfs, sizeof K.pfs, "%s", pe && *pe ? pe : "ff64148f");
    for (char *sv = NULL, *t = strtok_r(to, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(t); if (i < 0) LOG("[RED] [bot] keep: no screen %s", t); else K.to |= 1u << i; }
    if (K.from < 0 || !K.to) { LOG("[RED] [bot] keep: no screen %s, or none to show it on", fr); return; }
    K.on = 1; LOG("[bot] keep: %s's draw (%s, %ux%u) kept above on %d screen(s), fading in over %d frames%s", fr, K.fs, K.tw, K.th, __builtin_popcount(K.to), K.fade, K.fixed ? " (its rectangle given)" : "");
}
static void bot_keep_forget(uint64_t serial) {
    if (!K.on) return;
    if (K.src && K.src_ser == serial) K.src = NULL;
    if (K.t_ser == serial && K.fb) { vkDestroyFramebuffer(g_vk.dev, K.fb, NULL); vkDestroyImageView(g_vk.dev, K.tv, NULL); K.fb = VK_NULL_HANDLE; K.tv = VK_NULL_HANDLE; K.t_ser = 0; }
}
// the pass, its pipeline and the set (made once; the pass again for another target format)
static int bot_keep_pipe(VkFormat f) {
    VkDevice d = g_vk.dev;
    if (!K.pl) {
        VkDescriptorSetLayoutBinding lb = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb};
        VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps};
        VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
        VkShaderModuleCreateInfo vm = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof g_keep_vs, .pCode = g_keep_vs};
        VkShaderModuleCreateInfo fm = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof g_keep_fs, .pCode = g_keep_fs};
        if (vkCreateDescriptorSetLayout(d, &lc, NULL, &K.dsl) != VK_SUCCESS) return 0;
        VkPipelineLayoutCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &K.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
        VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 1, .pSetLayouts = &K.dsl};
        if (vkCreatePipelineLayout(d, &pc, NULL, &K.pl) != VK_SUCCESS || vkCreateDescriptorPool(d, &dc, NULL, &K.dp) != VK_SUCCESS || (ai.descriptorPool = K.dp, vkAllocateDescriptorSets(d, &ai, &K.ds)) != VK_SUCCESS
            || vkCreateSampler(d, &sc, NULL, &K.smp) != VK_SUCCESS || vkCreateShaderModule(d, &vm, NULL, &K.vs) != VK_SUCCESS || vkCreateShaderModule(d, &fm, NULL, &K.fsm) != VK_SUCCESS) {
            RED_ONCE(230, "[bot] keep: its layout, set, sampler or shaders could not be made"); K.on = 0; return 0; }
    }
    if (K.rp && K.rpfmt == f) return 1;
    if (K.pipe) { vkDestroyPipeline(d, K.pipe, NULL); K.pipe = VK_NULL_HANDLE; }
    if (K.fb) { vkDestroyFramebuffer(d, K.fb, NULL); vkDestroyImageView(d, K.tv, NULL); K.fb = VK_NULL_HANDLE; K.tv = VK_NULL_HANDLE; K.t_ser = 0; }
    if (K.rp) { vkDestroyRenderPass(d, K.rp, NULL); K.rp = VK_NULL_HANDLE; }
    VkAttachmentDescription at = {0, f, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
    VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &at, .subpassCount = 1, .pSubpasses = &sp};
    if (vkCreateRenderPass(d, &rc, NULL, &K.rp) != VK_SUCCESS) { RED_ONCE(231, "[bot] keep: no render pass for vk%d", f); K.rp = VK_NULL_HANDLE; return 0; }
    K.rpfmt = f;
    VkPipelineShaderStageCreateInfo st[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = K.vs, .pName = "main"},
                                             {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = K.fsm, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .maxDepthBounds = 1};
    VkPipelineColorBlendAttachmentState cba = {VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};   // (the HUD target's alpha is what shows through: 12-23, the scene's lights shone through the picked machine)
    VkPipelineColorBlendStateCreateInfo cb_ = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb_, .pDynamicState = &dy, .layout = K.pl, .renderPass = K.rp};
    if (vkCreateGraphicsPipelines(d, pcache(), 1, &gc, NULL, &K.pipe) != VK_SUCCESS) { RED_ONCE(232, "[bot] keep: its pipeline could not be made (vk%d)", f); K.pipe = VK_NULL_HANDLE; return 0; }
    LOG("[bot] keep: pass and pipeline for vk%d", f);
    return 1;
}
// ---- DM_BOT_STILL: a page that slides in or out never shown half way ----
// DM_BOT_STILL=screen:fs,tw,th:x|screen:...   (12-24, the user: ) the Checklist and
// its Rewards List slide sideways, and the rules, which go by where a piece is, sent each piece back and forth between the screens as it passed. That draw's left edge at x: the page
// is whole, and both screens' pictures are kept; away from it (or on the other screen of the list, not there yet) the kept ones stay on both screens; near x again they go over
// into the new page in ST_FADE frames. Held no longer than ST_MAX frames
#define ST_FADE 9
#define ST_MAX 75
#define ST_FEW 14
static struct { int gen, n, scr[4], have, moving, fade; char fs[4][17]; uint32_t w[4], h[4]; float x[4], at_x[4]; uint64_t at[4], f, last; float k;
    int from, arr, ps, hud; uint64_t to, hf;   // DM_BOT_ARRIVE; arr: frames left out running; ps: the screen of the last frame; hud: the frame's draws on the picture's size
    int cnt, cur; uint64_t got[2];   // two pictures taken in turn, the one a few frames older shown (the page's last frame has its strip emptied already)
    vtex *im[2]; VkImageView v[2], set_v[2], tv; VkFramebuffer fb; VkRenderPass fbrp; uint64_t t_ser; VkDescriptorPool dp; VkDescriptorSet ds[2]; } ST = {.gen = -1};
static void bot_still_init(void) {
    ST.gen = atomic_load(&vkb_bot_regen); ST.n = 0; ST.have = ST.moving = ST.fade = ST.cnt = 0; ST.got[0] = ST.got[1] = 0; const char *e = getenv("DM_BOT_STILL"); char b[300], nm[24], *sv = NULL; snprintf(b, sizeof b, "%s", e ? e : "");
    for (char *q = strtok_r(b, "|", &sv); q && ST.n < 4; q = strtok_r(NULL, "|", &sv)) { int i = ST.n; if (sscanf(q, " %23[^:]:%16[0-9a-f],%u,%u:%f", nm, ST.fs[i], &ST.w[i], &ST.h[i], &ST.x[i]) == 5 && (ST.scr[i] = bot_scr_find(nm)) >= 0) { ST.at[i] = 0; ST.n++; }
        else LOG("[RED] [bot] DM_BOT_STILL: \"%s\" not understood (screen:fs,tw,th:x)", q); }
    if (ST.n) LOG("[bot] still: %d screen(s)", ST.n);
    // DM_BOT_ARRIVE=from:screen|screen (12-24): the frames such a screen comes in from "from" (a load: a handful of draws; more than ST_FEW, another screen's pieces already) are not
    // shown, the ones before stay on both screens. The screen is known only in its second frame, so its pieces were still drawn above and none below, and the game stands still about
    // 0.4 s there (the pieces' first use): ghosts of them above, black below
    ST.from = -1; ST.to = 0; ST.arr = 0; ST.ps = -1; e = getenv("DM_BOT_ARRIVE"); snprintf(b, sizeof b, "%s", e ? e : ""); char *c = strchr(b, ':'); if (c) { *c = 0; ST.from = bot_scr_find(b);
        for (char *q = strtok_r(c + 1, "|", &sv); q; q = strtok_r(NULL, "|", &sv)) { int i = bot_scr_find(q); if (i >= 0) ST.to |= 1ull << i; else LOG("[RED] [bot] DM_BOT_ARRIVE: no screen %s", q); } }
    if (e && *e && ST.from < 0) LOG("[RED] [bot] DM_BOT_ARRIVE=\"%s\" not understood (from:screen|screen)", e); }
static void bot_still_note(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, const vtex *t0, uint64_t f) {   // a HUD draw: is it a page's own?
    if (ST.gen != atomic_load(&vkb_bot_regen)) { if (!B.ns) return; bot_still_init(); }
    if (ST.hf != f) { ST.hf = f; ST.hud = 0; } ST.hud++;
    for (int i = 0; i < ST.n; i++) if (t0 && t0->w == ST.w[i] && t0->h == ST.h[i] && bot_fs_is(k, ST.fs[i])) { float q[4]; if (!bot_ubox(dw, di, q) && !bot_vbox(dw, di, q)) continue;
        if (ST.at[i] != f || fabsf(q[0] - ST.x[i]) < fabsf(ST.at_x[i] - ST.x[i])) { ST.at[i] = f; ST.at_x[i] = q[0]; } } }
static void bot_still_forget(uint64_t serial) { if (ST.fb && ST.t_ser == serial) { vkDestroyFramebuffer(g_vk.dev, ST.fb, NULL); vkDestroyImageView(g_vk.dev, ST.tv, NULL); ST.fb = VK_NULL_HANDLE; ST.tv = VK_NULL_HANDLE; ST.t_ser = 0; } }
// DM_BOT_ARRIVE, at the frame's end (cur: its screen): 1, not to be shown. Only after a frame of the load itself was, and 8 running at most
static int bot_arrive(int cur, uint64_t f) {
    int ps = ST.ps, few = ST.hf != f || ST.hud <= ST_FEW, no = 0; ST.ps = cur; if (ST.gen < 0 || ST.from < 0) return 0;
    if (cur == ST.from && few) { ST.arr = 1; return 0; }   // the load
    if (ST.arr && ((cur == ST.from && !few) || (ps == ST.from && cur >= 0 && (ST.to >> cur & 1)))) no = ++ST.arr <= 9;
    if (!no) { if (ST.arr > 1) LOG("[bot] arrive: %d frame(s) left out before %s", ST.arr > 9 ? 8 : ST.arr - 1, cur >= 0 ? B.s[cur].name : "none"); ST.arr = 0; }
    return no;
}
static float bot_still_now(uint64_t f) { return !ST.n || ST.f != f ? 0 : ST.k > 0 ? ST.k + 2.f * (float)ST.cur : ST.k; }   // for the lower screen (vkb_frame still)
// at the frame's present draw (t0: the picture about to be shown above): 1 when the pass was ended
static int bot_still_draw(vtex *t0, uint64_t f) {
    if (!ST.n || ST.f == f) return 0;
    if (ST.last + 3 < f) { ST.have = ST.moving = ST.fade = ST.cnt = 0; ST.got[0] = ST.got[1] = 0; } ST.f = f; ST.k = 0;
    int in = -1; for (int i = 0; i < ST.n; i++) if (ST.scr[i] == B.scr) in = i;
    if (in < 0) return 0;   // (a frame or two without either: gone on from where it was)
    if (g_bot_shade_f && g_bot_shade_f + 4 >= f) { ST.have = ST.moving = ST.fade = ST.cnt = 0; ST.got[0] = ST.got[1] = 0; return 0; }
    ST.last = f; int take = 0, there = ST.at[in] == f && fabsf(ST.at_x[in] - ST.x[in]) <= (ST.moving ? 24.f : 1.5f);
    if (there && ST.moving) { LOG("[bot] still: %s there after %d frames", B.s[B.scr].name, ST.moving); ST.moving = 0; ST.fade = ST_FADE; }
    if (there) { if (ST.fade > 0) { ST.k = (float)ST.fade / (float)(ST_FADE + 1); ST.fade--; if (!ST.fade) { ST.cnt = 0; ST.got[0] = ST.got[1] = 0; } } else { take = ST.cnt % 4 < 2; if (take) ST.cur = ST.cnt / 4 % 2; ST.cnt++; } }
    else if (ST.have) { if (!ST.moving) { int o = ST.cur ^ 1; if (ST.got[o] && (!ST.got[ST.cur] || ST.got[ST.cur] + 4 > f)) ST.cur = o; }   // (the newest is too new)
        if (++ST.moving > ST_MAX) { LOG("[bot] still: given up on %s", B.s[B.scr].name); ST.have = ST.moving = 0; } else ST.k = 1; }
    if (!take && ST.k <= 0) return 0;
    if (t0->type != VK_IMAGE_TYPE_2D || t0->samples != VK_SAMPLE_COUNT_1_BIT || !(t0->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) || !(t0->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(t0->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) { RED_ONCE(238, "[bot] still: the present draw's texture (vk%d %ux%u) can't be kept", t0->fmt, t0->w, t0->h); ST.k = 0; ST.have = 0; return 0; }
    int was = P.active; rp_end(); VkCommandBuffer c = cb(); if (!c) return was;
    int u = ST.cur;
    if (take && (!ST.im[u] || ST.im[u]->w != t0->w || ST.im[u]->h != t0->h || ST.im[u]->fmt != t0->fmt)) {
        if (ST.im[u]) { if (ST.v[u]) vkDestroyImageView(g_vk.dev, ST.v[u], NULL); ST.v[u] = VK_NULL_HANDLE; vt_destroy(ST.im[u]); ST.im[u] = NULL; }
        tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 261 - (uint64_t)u; x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = t0->desc.format; x.d.width = t0->w; x.d.height = t0->h; x.d.depth = 1; x.d.levels = 1;
        vtex *h = vt_create(&x); VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t0->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (!h || h->fmt != t0->fmt || !(h->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !(h->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(h->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || (vc.image = h->img, vkCreateImageView(g_vk.dev, &vc, NULL, &ST.v[u])) != VK_SUCCESS) {
            RED_ONCE(239, "[bot] still: no image for the picture (vk%d %ux%u)", t0->fmt, t0->w, t0->h); if (h) vt_destroy(h); ST.v[u] = VK_NULL_HANDLE; ST.n = 0; return 1; }
        ST.im[u] = h; LOG("[bot] still: image %ux%u vk%d", h->w, h->h, h->fmt); }
    VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){t0->w, t0->h, 1};
    if (take) { cb_barrier(); vkCmdCopyImage(c, t0->img, VK_IMAGE_LAYOUT_GENERAL, ST.im[u]->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier(); ST.have = 1; ST.got[u] = f; ST.k = -1.f - (float)u; return 1; }
    if (!ST.im[u] || !ST.got[u] || ST.im[u]->w != t0->w || ST.im[u]->h != t0->h || ST.im[u]->fmt != t0->fmt) { ST.k = 0; ST.have = 0; return 1; }
    if (ST.k >= 1) { cb_barrier(); vkCmdCopyImage(c, ST.im[u]->img, VK_IMAGE_LAYOUT_GENERAL, t0->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier(); return 1; }
    if (!bot_keep_pipe(t0->fmt)) { ST.k = 0; return 1; }
    if (!ST.dp) { VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}; VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &ps};
        VkDescriptorSetLayout l2[2] = {K.dsl, K.dsl}; VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 2, .pSetLayouts = l2};
        if (vkCreateDescriptorPool(g_vk.dev, &dc, NULL, &ST.dp) != VK_SUCCESS || (ai.descriptorPool = ST.dp, vkAllocateDescriptorSets(g_vk.dev, &ai, ST.ds)) != VK_SUCCESS) { RED_ONCE(240, "[bot] still: no set"); ST.n = 0; ST.k = 0; return 1; } }
    { if (ST.set_v[u] != ST.v[u]) { VkDescriptorImageInfo ii = {K.smp, ST.v[u], VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ST.ds[u], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
        vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL); ST.set_v[u] = ST.v[u]; } }
    if (!ST.fb || ST.t_ser != t0->serial || ST.fbrp != K.rp) { bot_still_forget(ST.t_ser);
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t0->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t0->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &ST.tv) != VK_SUCCESS) { ST.tv = VK_NULL_HANDLE; ST.k = 0; return 1; }
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &ST.tv, .width = t0->w, .height = t0->h, .layers = 1};
        if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &ST.fb) != VK_SUCCESS) { vkDestroyImageView(g_vk.dev, ST.tv, NULL); ST.tv = VK_NULL_HANDLE; ST.fb = VK_NULL_HANDLE; ST.k = 0; return 1; }
        ST.t_ser = t0->serial; ST.fbrp = K.rp; }
    struct { float box[4], tint[4]; } pc = {{-1, -1, 1, 1}, {1, 1, 1, -ST.k}};
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = ST.fb, .renderArea = {{0, 0}, {t0->w, t0->h}}};
    cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)t0->w, (float)t0->h, 0, 1}; VkRect2D sc = {{0, 0}, {t0->w, t0->h}};
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &sc);
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &ST.ds[u], 0, NULL);
    vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(c, 6, 1, 0, 0); vkCmdEndRenderPass(c); cb_barrier(); bf_reset(); return 1;
}
// vk_draw_, a game draw (its pass prepared, not below): the kept draw noted on "from"; at the present draw the texture taken (when new) and the picture drawn on a
// "to" screen. 1 when the pass was ended (the caller prepares it again)
static int bot_keep_draw(const pipe_key *k, const p_draw *dw, const p_draw_idx *di) {
    if (!K.init) { if (!B.ns) return 0; bot_keep_init(); }
    if (P.bot || B.scr < 0 || !k->sh[1]) return 0;
    const tc_stage *ts = g_tc[1].s == k->sh[1] && g_tc[1].n > 0 ? &g_tc[1] : NULL; vtex *t0 = ts ? ts->e[0].v : NULL;
    uint64_t f = atomic_load(&g_presents) + 1;
    if (ST.n && t0 && bot_fs_is(k, K.pfs[0] ? K.pfs : "ff64148f") && bot_still_draw(t0, f)) return 1;   // DM_BOT_STILL
    if (!K.on) return 0;
    if (B.scr == K.from && t0 && t0->w == K.tw && t0->h == K.th && bot_fs_is(k, K.fs)) {
        K.src = t0; K.src_ser = t0->serial; K.src_f = f;
        if (!K.fixed) { float bx[4]; if (bot_vbox(dw, di, bx)) memcpy(K.box, bx, sizeof bx); }
        return 0; }
    if (!bot_fs_is(k, K.pfs) || !t0) return 0;
    int take = K.src && K.src_f == f && (!K.has || K.held_src != K.src_ser || (!K.fixed && memcmp(K.box, K.hbox, sizeof K.box)));
    int show = K.has && (K.to >> B.scr & 1);
    if (!take && !show) { K.shown = 0; return 0; }
    if (show && (t0->type != VK_IMAGE_TYPE_2D || t0->samples != VK_SAMPLE_COUNT_1_BIT || !(t0->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))) { RED_ONCE(233, "[bot] keep: the present draw's texture (vk%d %ux%u) is no colour target", t0->fmt, t0->w, t0->h); return 0; }
    int was = P.active; rp_end();
    VkCommandBuffer c = cb(); if (!c) return was;
    if (take) {
        vtex *s = K.src, *h = K.held;
        if (!h || h->w != s->w || h->h != s->h || h->fmt != s->fmt) {
            if (h) { K.held = NULL; K.has = 0; if (K.hv) { vkDestroyImageView(g_vk.dev, K.hv, NULL); K.hv = VK_NULL_HANDLE; } vt_destroy(h); }
            tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 260; x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = s->desc.format;
            x.d.width = s->w; x.d.height = s->h; x.d.depth = 1; x.d.levels = 1;
            h = vt_create(&x);
            if (!h || h->fmt != s->fmt || !(h->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !(h->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !(s->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
                RED_ONCE(234, "[bot] keep: no image for the picture (vk%d %ux%u: made as vk%d)", s->fmt, s->w, s->h, h ? h->fmt : 0); if (h) vt_destroy(h); return 1; }
            VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = h->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = h->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            if (vkCreateImageView(g_vk.dev, &vc, NULL, &K.hv) != VK_SUCCESS) { RED_ONCE(235, "[bot] keep: no view of its image"); vt_destroy(h); return 1; }
            K.held = h; }
        VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){s->w, s->h, 1};
        cb_barrier(); vkCmdCopyImage(c, s->img, VK_IMAGE_LAYOUT_GENERAL, h->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier();
        if (!K.fixed) memcpy(K.hbox, K.box, sizeof K.box);
        K.held_src = K.src_ser; K.has = 1;
        LOG("[bot] keep: taken on %s (%ux%u vk%d, at %.0f,%.0f %.0fx%.0f)", B.s[B.scr].name, s->w, s->h, s->fmt, K.hbox[0], K.hbox[1], K.hbox[2] - K.hbox[0], K.hbox[3] - K.hbox[1]);
        if (!show) return 1; }
    if (!bot_keep_pipe(t0->fmt)) return 1;
    if (!K.fb || K.t_ser != t0->serial || K.tw_ != t0->w || K.th_ != t0->h) {
        if (K.fb) { vkDestroyFramebuffer(g_vk.dev, K.fb, NULL); vkDestroyImageView(g_vk.dev, K.tv, NULL); K.fb = VK_NULL_HANDLE; K.tv = VK_NULL_HANDLE; }
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t0->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t0->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &K.tv) != VK_SUCCESS) { K.tv = VK_NULL_HANDLE; RED_ONCE(236, "[bot] keep: no view of the target"); return 1; }
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &K.tv, .width = t0->w, .height = t0->h, .layers = 1};
        if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &K.fb) != VK_SUCCESS) { vkDestroyImageView(g_vk.dev, K.tv, NULL); K.tv = VK_NULL_HANDLE; K.fb = VK_NULL_HANDLE; RED_ONCE(237, "[bot] keep: no framebuffer"); return 1; }
        K.t_ser = t0->serial; K.tw_ = t0->w; K.th_ = t0->h; }
    { static VkImageView set_v; if (set_v != K.hv) { VkDescriptorImageInfo ii = {K.smp, K.hv, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = K.ds, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
        vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL); set_v = K.hv; } }
    if (K.last_f + 1 != f && K.last_f != f) K.shown = 0;
    if (K.last_f != f) K.shown++;
    K.last_f = f;
    float W = (float)t0->w / 1920.f, H = (float)t0->h / 1080.f;   // the rectangle's pixels (1920x1080 as shown) in the target's
    struct { float box[4], tint[4]; } pc = {{K.hbox[0] * W / t0->w * 2.f - 1.f, K.hbox[1] * H / t0->h * 2.f - 1.f, K.hbox[2] * W / t0->w * 2.f - 1.f, K.hbox[3] * H / t0->h * 2.f - 1.f},
        {1, 1, 1, K.shown >= K.fade ? 1.f : (float)K.shown / (float)K.fade}};
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = K.fb, .renderArea = {{0, 0}, {t0->w, t0->h}}};
    cb_barrier();
    vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)t0->w, (float)t0->h, 0, 1}; VkRect2D sc = {{0, 0}, {t0->w, t0->h}};
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &sc);
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &K.ds, 0, NULL);
    vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(c, 6, 1, 0, 0);
    vkCmdEndRenderPass(c);
    cb_barrier(); bf_reset();   // our pipeline and dynamic state: the game's next draw binds its own again
    if (K.shown == 1) LOG("[bot] keep: shown on %s", B.s[B.scr].name);
    return 1;
}

#include "gfx_vk_items.inc"   // DM_BOT_ITEMS: what lies about in the world, on the map
// DM_BOT_UNDER (above): at the present, before the frame's last commands go: the under image drawn into the lower screen's, below what is there. Both hold premultiplied
// colour and, as alpha, what still shows through: colour = there + its alpha * under, alpha = both multiplied
// DM_BOT_ALONE=screen|screen:g:x,y,w,h (12-24): while no stats are held (DM_BOT_HUDKEEP) that group goes there on that screen instead of its own place (Road Trip's stage track, large)
static void bot_alone(void) {
    if (!B.nr) return;   // (the screens and groups not read yet)
    extern _Atomic int g_bot_held; static int gen = -1, g, on; static char nm[80]; static float at[4], own[4]; if (gen != atomic_load(&vkb_bot_regen)) { gen = atomic_load(&vkb_bot_regen); on = 0; g = -1; const char *e = getenv("DM_BOT_ALONE");
        if (e && *e) { if (sscanf(e, " %79[^:]:%d:%f,%f,%f,%f", nm, &g, at, at + 1, at + 2, at + 3) != 6 || g < 0 || g >= BOT_NG || !B.hasg[g]) { LOG("[RED] [bot] DM_BOT_ALONE=\"%s\" not understood (screen:group:x,y,w,h)", e); g = -1; } else memcpy(own, B.dst[g], 16); } }
    if (g < 0) return; int want = B.scr >= 0 && B.scr < BOT_NS && strstr(nm, B.s[B.scr].name) && !atomic_load(&g_bot_held); if (want != on) { on = want; memcpy(B.dst[g], on ? at : own, 16); } }
static void bot_under_end(void) {
    bot_alone();
    uint64_t now = atomic_load(&g_presents) + 1; int i = B.cur; mp_frame(now); if (MP.live == now) { rp_end(); if (!bot_under_image(i)) UN.used = 0; } if (!UN.used) return; UN.used = 0; VkDevice d = g_vk.dev; if (UN.cleared_at != now) return;
    rp_end(); vtex *u = UN.im[i], *t = bot_image(i); VkCommandBuffer c = cb(); if (!u || !t || !c || !bot_keep_pipe(t->fmt)) return;
    if (B.cleared_at != now) {   // nothing else below this frame
        VkClearColorValue cc; memcpy(cc.float32, B.bg, sizeof B.bg); VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        cb_barrier(); vkCmdClearColorImage(c, t->img, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &all); B.cleared_at = now; }
    if (!UN.dp) { VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}; VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 3, .poolSizeCount = 1, .pPoolSizes = &ps};
        VkDescriptorSetLayout l[3] = {K.dsl, K.dsl, K.dsl}; VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 3, .pSetLayouts = l};
        if (vkCreateDescriptorPool(d, &dc, NULL, &UN.dp) != VK_SUCCESS || (ai.descriptorPool = UN.dp, vkAllocateDescriptorSets(d, &ai, UN.ds)) != VK_SUCCESS) { RED_ONCE(241, "[bot] under: no descriptor sets"); UN.any = 0; return; } }
    if (!UN.v[i]) { VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = u->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = u->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(d, &vc, NULL, &UN.v[i]) != VK_SUCCESS) { UN.v[i] = VK_NULL_HANDLE; RED_ONCE(242, "[bot] under: no view"); return; }
        VkDescriptorImageInfo ii = {K.smp, UN.v[i], VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = UN.ds[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
        vkUpdateDescriptorSets(d, 1, &wr, 0, NULL); }
    mp_quad(c, i, u, UN.v[i], now); mi_draw(c, i, u, UN.v[i], now); c = cb(); if (!c) return;
    if (UN.tim[i] != t) {   // (an older image of another size is left, as bot_image leaves it)
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(d, &vc, NULL, &UN.tv[i]) != VK_SUCCESS) return;
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &UN.tv[i], .width = t->w, .height = t->h, .layers = 1};
        if (vkCreateFramebuffer(d, &fc, NULL, &UN.fb[i]) != VK_SUCCESS) return; UN.tim[i] = t; }
    if (!UN.pipe) {
        VkPipelineShaderStageCreateInfo st[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = K.vs, .pName = "main"},
                                                 {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = K.fsm, .pName = "main"}};
        VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
        VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo dz = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .maxDepthBounds = 1};
        VkPipelineColorBlendAttachmentState cba = {VK_TRUE, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};
        VkPipelineColorBlendStateCreateInfo cb_ = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba};
        VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}; VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
        VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
            .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &dz, .pColorBlendState = &cb_, .pDynamicState = &dy, .layout = K.pl, .renderPass = K.rp};
        if (vkCreateGraphicsPipelines(d, pcache(), 1, &gc, NULL, &UN.pipe) != VK_SUCCESS) { UN.pipe = VK_NULL_HANDLE; RED_ONCE(243, "[bot] under: no pipeline"); return; } }
    struct { float box[4], tint[4]; } pc = {{-1, -1, 1, 1}, {1, 1, 1, 1}};
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = UN.fb[i], .renderArea = {{0, 0}, {t->w, t->h}}};
    cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)t->w, (float)t->h, 0, 1}; VkRect2D r = {{0, 0}, {t->w, t->h}};
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, UN.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &r);
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &UN.ds[i], 0, NULL);
    vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0);
    vkCmdEndRenderPass(c); cb_barrier(); mi_ui(c, i, t, now); bf_reset(); B.used = 1;
}

// ---- DM_BOT_PICKED: the picked tile's own picture large above, behind the screen's pieces ----
// DM_BOT_PICKED=screen:mark fs,w,h:pic fs:x,y,w,h:light:before fs,tw,th   (12-23, the user on Road Trip's machine pick, its grid moved below: 
//) on that screen the draw of mark fs whose second texture is w x h is the picked tile's; the pic fs draw whose middle
// lies in its box is the tile's picture (its second texture). It is copied once (a slot a picture) and drawn above, whole, in the middle of x,y,w,h (1920x1080 from the top
// left as shown), at light percent, just before the frame's first draw of before fs with a first texture tw x th (0: any): what the game draws from there on lies over it
enum { PKD_N = 24 };
static struct { int init, on, scr; char mfs[17], pfs[17], bfs[17]; uint32_t mw, mh, bw, bh, pw, ph; float r[4], light; float mark[4]; uint64_t mark_f, drawn_f; int cur, blur, prev; uint64_t cur_f, want_f; vtex *want; int want_i, rg, pmin; float fill[4];
    struct { uint64_t src, used; vtex *im; VkImageView v; VkDescriptorSet ds; } s[PKD_N]; int n; VkDescriptorPool dp;
    struct { uint64_t ser; VkImageView v; VkFramebuffer fb; VkRenderPass rp; } t[4]; int tn; } PD = {.cur = -1};
// ...,tw,th:blur (12-23, the user on the Checklist: ): the picture as a wash of its colours, over the whole rectangle, one
// fading into the next
// (12-24: pic fs,w,h+: at least that large (the machines' pictures are each cut to their own size); :fill=rrggbb at the end: the whole picture filled with that first)
// (12-23: DM_BOT_PICKED2, DM_BOT_PICKED3, a second and third screen's (City Trial's stadium vote); pic fs may be fs,w,h: its second texture's size; the mark may be a small tag inside the tile too)
static int g_pd_which;
static void bot_picked_init(void) {
    PD.init = 1; PD.on = 0; PD.rg = atomic_load(&vkb_bot_regen); const char *e = getenv(g_pd_which == 2 ? "DM_BOT_PICKED3" : g_pd_which ? "DM_BOT_PICKED2" : "DM_BOT_PICKED"); if (!e || !*e) return; char sc[24], pf[33]; PD.bw = PD.bh = PD.pw = PD.ph = 0; PD.mark_f = 0; PD.cur = PD.prev = -1; PD.blur = strstr(e, ":blur") != NULL;
    if (sscanf(e, " %23[^:]:%16[^,],%u,%u:%32[^:]:%f,%f,%f,%f:%f:%16[^,],%u,%u", sc, PD.mfs, &PD.mw, &PD.mh, pf, &PD.r[0], &PD.r[1], &PD.r[2], &PD.r[3], &PD.light, PD.bfs, &PD.bw, &PD.bh) < 11
        || (PD.scr = bot_scr_find(sc)) < 0) { LOG("[RED] [bot] DM_BOT_PICKED=\"%s\" not understood (screen:mark fs,w,h:pic fs:x,y,w,h:light:before fs,tw,th)", e); return; }
    if (sscanf(pf, "%16[^,],%u,%u", PD.pfs, &PD.pw, &PD.ph) != 3) PD.pw = PD.ph = 0; PD.pmin = strchr(pf, '+') != NULL;
    PD.fill[3] = 0; { const char *q = strstr(e, ":fill="); unsigned v; if (q && sscanf(q + 6, "%6x", &v) == 1) { for (int i = 0; i < 3; i++) { float u = (float)(v >> (16 - 8 * i) & 255) / 255.f; PD.fill[i] = u <= .04045f ? u / 12.92f : powf((u + .055f) / 1.055f, 2.4f); } PD.fill[3] = 1; } }
    PD.on = 1; LOG("[bot] picked: %s's picked tile large above", sc);
}
static void bot_picked_forget(uint64_t serial) {
    if (PD.want && PD.want->serial == serial) { PD.want = NULL; PD.s[PD.want_i].src = 0; }   // gone before it was copied
    for (int i = 0; i < PD.tn; i++) if (PD.t[i].ser == serial && PD.t[i].fb) { vkDestroyFramebuffer(g_vk.dev, PD.t[i].fb, NULL); vkDestroyImageView(g_vk.dev, PD.t[i].v, NULL); PD.t[i].fb = VK_NULL_HANDLE; PD.t[i].ser = 0; }
}
// vk_draw_, a game draw above with its pass prepared: 1 when the pass was ended (the caller prepares it again)
static int bot_picked_draw(const pipe_key *k) {
    if (!PD.on || P.bot || B.scr != PD.scr || (PD.cur < 0 && !PD.want) || !k->sh[1] || P.w != 1920 || P.h != 1080) return 0;
    uint64_t f = atomic_load(&g_presents) + 1; vtex *t = P.cv[0];
    if (PD.drawn_f == f || PD.mark_f + 2 < f || !t || P.clv[0] || P.cly[0] || !bot_fs_is(k, PD.bfs)) return 0;
    if (PD.bw) { const tc_stage *ts = g_tc[1].s == k->sh[1] && g_tc[1].n > 0 ? &g_tc[1] : NULL; const vtex *t0 = ts ? ts->e[0].v : NULL; if (!t0 || t0->w != PD.bw || t0->h != PD.bh) return 0; }
    if (t->type != VK_IMAGE_TYPE_2D || t->samples != VK_SAMPLE_COUNT_1_BIT || !(t->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return 0;
    PD.drawn_f = f; int was = P.active; rp_end(); VkCommandBuffer c = cb(); if (!c || !bot_keep_pipe(t->fmt)) return was;
    if (PD.want) { vtex *s = PD.want, *h = PD.s[PD.want_i].im; PD.want = NULL;   // the new picture, copied outside any pass
        VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){s->w, s->h, 1};
        cb_barrier(); vkCmdCopyImage(c, s->img, VK_IMAGE_LAYOUT_GENERAL, h->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier(); if (PD.cur != PD.want_i || !PD.cur_f) { PD.prev = PD.cur; PD.cur = PD.want_i; PD.cur_f = f;
        LOG("[bot] picked: picture %d, %ux%u vk%d", PD.cur, h->w, h->h, h->fmt); } }
    int q = -1; for (int i = 0; i < PD.tn; i++) if (PD.t[i].fb && PD.t[i].ser == t->serial && PD.t[i].rp == K.rp) q = i;
    if (q < 0) { for (int i = 0; i < PD.tn; i++) if (!PD.t[i].fb) q = i; if (q < 0) { if (PD.tn == 4) { RED_ONCE(238, "[bot] picked: more than 4 targets"); return was; } q = PD.tn++; }
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &PD.t[q].v) != VK_SUCCESS) return was;
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &PD.t[q].v, .width = t->w, .height = t->h, .layers = 1};
        if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &PD.t[q].fb) != VK_SUCCESS) { vkDestroyImageView(g_vk.dev, PD.t[q].v, NULL); PD.t[q].fb = VK_NULL_HANDLE; return was; }
        PD.t[q].ser = t->serial; PD.t[q].rp = K.rp; }
    const vtex *im = PD.s[PD.cur].im; float sc = PD.r[2] / (float)im->w, sy = PD.r[3] / (float)im->h; if (!PD.blur) { if (sy < sc) sc = sy; else sy = sc; }
    float w = (float)im->w * sc / 960.f, h = (float)im->h * sy / 540.f, x = (PD.r[0] + PD.r[2] / 2) / 960.f - 1.f - w / 2, y = (PD.r[1] + PD.r[3] / 2) / 540.f - 1.f - h / 2, l = PD.light / 100.f;
    struct { float box[4], tint[4]; } pc = {{x, y, x + w, y + h}, {l, l, l, 1}}; if (PD.blur) pc.tint[0] = pc.tint[1] = pc.tint[2] = 1.f;   // (a wash: light is how strongly it lies over the paper)
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = PD.t[q].fb, .renderArea = {{0, 0}, {t->w, t->h}}};
    cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    if (PD.fill[3] > 0) { VkClearAttachment ca = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT}; memcpy(ca.clearValue.color.float32, PD.fill, 16); VkClearRect cr = {{{0, 0}, {t->w, t->h}}, 0, 1}; vkCmdClearAttachments(c, 1, &ca, 1, &cr); }
    VkViewport v = {0, 0, (float)t->w, (float)t->h, 0, 1}; VkRect2D r = {{0, 0}, {t->w, t->h}};
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &r);
    float in = PD.blur && PD.prev >= 0 && PD.prev != PD.cur && PD.s[PD.prev].im && f - PD.cur_f < 14 ? (float)(f - PD.cur_f + 1) / 15.f : 1.f;   // (the wash before it below, while the new one fades in)
    for (int j = in < 1.f ? 0 : 1; j < 2; j++) { int q1 = j ? PD.cur : PD.prev; pc.tint[3] = PD.blur ? 2.f + l * (j ? in : 1.f - in) : 1.f; PD.s[q1].used = f;
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &PD.s[q1].ds, 0, NULL);
        vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0); }
    vkCmdEndRenderPass(c); cb_barrier(); bf_reset();
    return 1;
}
// bot_pick, each draw of that screen (the tiles are moved below, so never reach the call above): the mark's box, and the picture in it copied into its slot
static void bot_picked_note(const pipe_key *k, const p_draw *dw, const p_draw_idx *di, vtex *t1, uint64_t f) {
    if (!PD.init || PD.rg != atomic_load(&vkb_bot_regen)) bot_picked_init();
    // (12-24: a copy asked for as the screen was left was never done: the mark not noted meanwhile, nothing drawn, no other screen's entry taken: the background gone from then on)
    if (PD.want && PD.want_f + 2 < f) { if (PD.want_i != PD.cur || !PD.cur_f) PD.s[PD.want_i].src = 0; PD.want = NULL; }
    if (!PD.want && (!PD.on || B.scr != PD.scr)) { static int no = -2, nog; if (nog != PD.rg) { nog = PD.rg; no = -2; } if (no == B.scr) return;   // the other one's screen? (a screen of neither is remembered)
        int ok = 0; for (int i = 0; i < 3 && !ok; i++) { g_pd_which = (g_pd_which + 1) % 3; bot_picked_init(); ok = PD.on && PD.scr == B.scr; } if (!ok) { no = B.scr; return; } no = -2; }
    float b[4]; if (!PD.on || B.scr != PD.scr || !t1) return;
    if (t1->w == PD.mw && t1->h == PD.mh && bot_fs_is(k, PD.mfs)) { if (bot_ubox(dw, di, b)) { memcpy(PD.mark, b, sizeof b); PD.mark_f = f; } return; }
    if (PD.want) return;
    if (PD.mark_f + 1 < f || !bot_fs_is(k, PD.pfs) || (PD.pw && (PD.pmin ? t1->w < PD.pw || t1->h < PD.ph : t1->w != PD.pw || t1->h != PD.ph)) || !bot_ubox(dw, di, b)) return;
    float cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2; float mx = (PD.mark[0] + PD.mark[2]) / 2, my = (PD.mark[1] + PD.mark[3]) / 2;
    if ((cx < PD.mark[0] || cx > PD.mark[2] || cy < PD.mark[1] || cy > PD.mark[3]) && (mx < b[0] || mx > b[2] || my < b[1] || my > b[3])) return;
    if (PD.cur >= 0 && PD.s[PD.cur].src == t1->serial) { if (PD.blur || f - PD.cur_f < 90) { PD.want = t1; PD.want_i = PD.cur; PD.want_f = f; } return; }   // (copied again: its pixels come in after its first draw)
    for (int i = 0; i < PD.n; i++) if (PD.s[i].src == t1->serial && PD.s[i].im) { PD.prev = PD.cur; PD.cur = i; PD.cur_f = f; return; }
    if (t1->type != VK_IMAGE_TYPE_2D || !(t1->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) { RED_ONCE(239, "[bot] picked: its picture (vk%d %ux%u) cannot be copied", t1->fmt, t1->w, t1->h); return; }
    VkDevice d = g_vk.dev; int i = PD.n;
    if (i == PKD_N) { i = 0; for (int j = 1; j < PKD_N; j++) if (PD.s[j].used < PD.s[i].used) i = j; if (PD.s[i].used + 60 > f) return;   // the one longest unseen, no frame of it still on the GPU
        vkDestroyImageView(d, PD.s[i].v, NULL); vt_destroy(PD.s[i].im); PD.s[i].im = NULL; PD.s[i].src = 0; }
    if (!bot_keep_pipe(P.cv[0] && !P.bot ? P.cv[0]->fmt : K.rp ? K.rpfmt : VK_FORMAT_R8G8B8A8_SRGB)) return;   // (its set layout and sampler)
    if (!PD.dp) { VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, PKD_N}; VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = PKD_N, .poolSizeCount = 1, .pPoolSizes = &ps};
        if (vkCreateDescriptorPool(d, &dc, NULL, &PD.dp) != VK_SUCCESS) { PD.on = 0; return; } }
    if (!PD.s[i].ds) { VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = PD.dp, .descriptorSetCount = 1, .pSetLayouts = &K.dsl};
        if (vkAllocateDescriptorSets(d, &ai, &PD.s[i].ds) != VK_SUCCESS) { PD.on = 0; return; } }
    tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 300 - (uint64_t)i; x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = t1->desc.format;
    x.d.width = t1->w; x.d.height = t1->h; x.d.depth = 1; x.d.levels = 1; vtex *h = vt_create(&x);
    if (!h || h->fmt != t1->fmt || !(h->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) { RED_ONCE(240, "[bot] picked: no image for the picture (vk%d %ux%u)", t1->fmt, t1->w, t1->h); if (h) vt_destroy(h); PD.on = 0; return; }
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = h->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = h->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(d, &vc, NULL, &PD.s[i].v) != VK_SUCCESS) { vt_destroy(h); return; }
    PD.s[i].im = h; PD.s[i].src = t1->serial; PD.s[i].used = f; if (i == PD.n) PD.n++;
    VkDescriptorImageInfo ii = {K.smp, PD.s[i].v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = PD.s[i].ds, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(d, 1, &wr, 0, NULL);
    PD.want = t1; PD.want_i = i; PD.want_f = f;
}

// ---- DM_BOT_HOLD (above): the card after a hidden draw, held ----
static int bot_hold_wants(int g) { for (int i = 0; i < g_nbh; i++) if (g_bh[i].g == g && g_bh[i].scr == B.scr) return 1; return 0; }
// a texture or target that goes (vkb_frame_forget): a pass that drew into it is forgotten, the held picture's own image too
static void bot_hold_forget(uint64_t serial) {
    bot_keep_forget(serial); bot_still_forget(serial); bot_picked_forget(serial);
    if (g_snap_last && g_snap_last->serial == serial) g_snap_last = NULL;
    for (int i = 0; i < (g_nsnap > 0 ? g_nsnap : 0); i++) for (int j = 0; j < 2; j++) if (g_snap[i].s[j] && g_snap[i].s[j]->serial == serial) { g_snap[i].s[j] = NULL; if (g_snap[i].cur == j) g_snap[i].at = 0; }
    for (int i = 0; i < g_nbh; i++) { bot_hold_t *h = &g_bh[i];
        if (h->img && h->img_ser == serial) { h->armed = 0; h->img = NULL; h->ncard = 0; }
        if (h->s && h->s->serial == serial) { h->s = NULL; h->held = 0; } }
}
// vk_draw_, a draw of group g's hide rule left out of the game's target P.cv[0] (prepared): the passes after it on that target are watched for the card
static void bot_hold_hide(int g) {
    vtex *t = P.cv[0]; if (!t || P.bot) return;
    for (int i = 0; i < g_nbh; i++) { bot_hold_t *h = &g_bh[i]; if (h->g != g || h->scr != B.scr) continue;
        if (h->armed && h->img == t) continue;   // a second hidden draw into the same target: the card draws counted so far stay
        if (h->armed && !P.active) bot_hold_end(h);   // another target's (not ended by a draw elsewhere): ended first
        h->armed = 1; h->img = t; h->img_ser = t->serial; h->lv = P.clv[0]; h->ly = P.cly[0]; h->ncard = 0; h->iser = 0; h->iw = h->ih = 0; }
}
// vk_draw_, a draw into the game's targets (prepared, not left out): one into the watched target with the card's shader is counted; one into another target
// (its pass not begun yet: the watched target is done) ends the watch, before this draw can read the target
static void bot_hold_draw(const pipe_key *k) {
    for (int i = 0; i < g_nbh; i++) { bot_hold_t *h = &g_bh[i]; if (!h->armed) continue;
        if (P.cv[0] == h->img && !P.bot) {
            if (!bot_fs_is(k, h->fs)) continue;
            h->ncard++;
            const tc_stage *t = k->sh[1] && g_tc[1].s == k->sh[1] && g_tc[1].n > 0 ? &g_tc[1] : NULL; const vtex *t0 = t ? t->e[0].v : NULL;
            if (t0 && t0->w * t0->h > 1) { h->iser = t0->serial; h->iw = t0->w; h->ih = t0->h; }   // the icon (the card's colour fill is 1x1)
            continue; }
        if (P.active) { RED_ONCE(220, "[bot] hold: a draw into another target inside an open pass (the card's target not ended): its card not held this frame"); h->armed = 0; h->img = NULL; continue; }
        bot_hold_end(h); }
}
// the held picture's image: the target's format, w x h (made again when either changes)
static vtex *bot_hold_image(bot_hold_t *h, const vtex *t) {
    if (h->s && h->s->fmt == t->fmt && h->s->w == h->w && h->s->h == h->h) return h->s;
    if (h->s) { vtex *o = h->s; h->s = NULL; h->held = 0; vt_destroy(o); }
    tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 120 - (uint64_t)(h - g_bh); x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = t->desc.format;
    x.d.width = h->w; x.d.height = h->h; x.d.depth = 1; x.d.levels = 1;
    vtex *s = vt_create(&x);
    if (!s || s->fmt != t->fmt || (s->usage & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) != (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        RED_ONCE(221, "[bot] hold: no image for the card (vk%d %ux%u: made as vk%d)", t->fmt, h->w, h->h, s ? s->fmt : 0); if (s) vt_destroy(s); return NULL; }
    LOG("[bot] hold: card image %ux%u vk%d", s->w, s->h, s->fmt);
    return h->s = s;
}
// outside a render pass, once the game is done with the watched target this frame: the card's first frame taken into the held picture, else the held picture put back
static void bot_hold_end(bot_hold_t *h) {
    vtex *t = h->img; int n = h->ncard; h->armed = 0; h->img = NULL; h->ncard = 0;
    if (!t || B.scr != h->scr) return;
    uint64_t f = atomic_load(&g_presents) + 1;
    int fresh = 0;
    if (n) { fresh = !h->held || h->last_card + 4 < f || (h->iser && (h->iser != h->hser || h->iw != h->hw || h->ih != h->hh)); h->last_card = f; }   // a new card: none in the 4 frames before, or another icon
    if (!fresh && !h->held) return;
    uint32_t tw = t->w >> h->lv ? t->w >> h->lv : 1, th = t->h >> h->lv ? t->h >> h->lv : 1;
    if (t->type != VK_IMAGE_TYPE_2D || t->samples != VK_SAMPLE_COUNT_1_BIT || t->aspect != VK_IMAGE_ASPECT_COLOR_BIT || h->x >= tw || h->y >= th
        || (t->usage & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) != (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        RED_ONCE(222, "[bot] hold: the card's target (vk%d %ux%u) cannot be copied, or the rectangle %u,%u is outside it", t->fmt, tw, th, h->x, h->y); return; }
    vtex *s = bot_hold_image(h, t); if (!s) return;
    uint32_t w = h->w < tw - h->x ? h->w : tw - h->x, hh = h->h < th - h->y ? h->h : th - h->y;
    VkCommandBuffer c = cb(); if (!c) return;   // (ends no pass: none is open here)
    VkImageSubresourceLayers ts = {VK_IMAGE_ASPECT_COLOR_BIT, h->lv, h->ly, 1}, ss = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    VkImageCopy r; memset(&r, 0, sizeof r); r.extent = (VkExtent3D){w, hh, 1};
    if (fresh) { r.srcSubresource = ts; r.srcOffset = (VkOffset3D){(int32_t)h->x, (int32_t)h->y, 0}; r.dstSubresource = ss; }
    else { r.srcSubresource = ss; r.dstSubresource = ts; r.dstOffset = (VkOffset3D){(int32_t)h->x, (int32_t)h->y, 0}; }
    cb_barrier();   // after the pass's colour writes; and the copy before whatever reads the target next (the desk's panel)
    vkCmdCopyImage(C->cb, fresh ? t->img : s->img, VK_IMAGE_LAYOUT_GENERAL, fresh ? s->img : t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    cb_barrier();
    if (fresh) { h->held = 1; h->hser = h->iser; h->hw = h->iw; h->hh = h->ih; h->snaps++;
        LOG("[bot] hold: card snapshot (icon %ux%u) on %s (frame %llu, %llu so far)", h->iw, h->ih, B.s[h->scr].name, (unsigned long long)f, (unsigned long long)h->snaps); }
}
