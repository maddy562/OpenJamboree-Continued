/* OpenJamboree-Continued in-game Quick Settings overlay: F1 (rebindable, or View+Menu / Minus+Plus on a pad)
   opens and closes it over the game; Esc cancels capture or closes it when open.
   Visual design, themes, two-pane option rows, gliding tab underline, sliding page transitions, toast notices,
   and corner performance metrics panel are modelled on Buguinha0202/SuperstarsRecomp (MIT) and SavageWindRecomp (MIT).
   Dear ImGui (MIT, runtime/imgui) drawn with its OpenGL 3 backend on the GL thread, right before SwapBuffers
   (backend_win32.c and backend_x11.c: backend_gl_swap). Settings go through ini_set_apply (main.c) so the menu
   and the .ini file always agree. While the menu is open the game gets no keyboard, mouse or pad input. */
#include "imgui/imgui.h"
#include "imgui/imgui_impl_opengl3.h"
#include "imgui/imgui_internal.h"   /* ClearActiveID, ClosePopupToLevel */
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
typedef long LONG;
/* the window threads pass Windows key codes; backend_x11.c turns X11 keys into these */
enum { VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0D, VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12, VK_ESCAPE = 0x1B,
       VK_SPACE = 0x20, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23, VK_HOME = 0x24, VK_LEFT = 0x25, VK_UP = 0x26,
       VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_DELETE = 0x2E };
#endif
#include <GL/gl.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <vector>
#ifndef APIENTRY
#define APIENTRY
#endif

extern "C" {
const char* ini_value(const char* k, const char* def);
void ini_set_apply(const char* k, const char* v);
void backend_window_size(int* w, int* h);
void backend_request_fullscreen(int on);
int backend_is_fullscreen(void);
int backend_can_topmost(void);
void backend_open_folder(const char* path);
void backend_request_quit(void);
int lan_menu_ifaces(char labels[][128], char ips[][20], int max);
const char* lan_if_name(void);
const char* lan_if_kind_name(void);
int lan_if_nobc(void);
int lan_lobby_list(char nick[][32], char ip[][20], int* host, unsigned short* port, int max);
void online_server_start(void);
int online_on(void);
unsigned lan_ip(void);
void* backend_gl_proc(const char* n);
int plat_mkdir(const char* path);
void lan_firewall_check(void);
void lan_firewall_fix(void);
int lan_firewall_state(void);
void lan_reach_check(void);
int lan_auto_hosting(void);
int lan_off_host_net(void);
int lan_reach_state(char* ip, unsigned short* port);
int keybind_count(void);
const char* keybind_get(int i);
int keybind_set(int i, int vk);
void keybind_reset(void);
int padbind_count(void);
const char* padbind_name(int src);
int padbind_src(int i);
int padbind_from_phys(unsigned hit);
void padbind_set(int i, int src);
void padbind_reset(void);
int backend_pad_kind(void);
void gpu_gl_res_info(float* vram_max, int* scene_w, int* scene_h);
int hotkey_vk(int a); const char* hotkey_name(int vk); const char* hotkey_label(int a);
int hotkey_set(int a, int vk); void hotkey_reset(void);
int hid_get_single(void); void hid_set_single(int on);
extern char g_exename[], g_exedir[];
}

/* ---------------------------------------------------------------- input queue (any thread -> GL thread) */
enum { EV_KEY, EV_CHAR, EV_MOUSE_POS, EV_MOUSE_BTN, EV_WHEEL, EV_PAD };
struct Ev { int type, a, b; float f; };
static Ev g_q[256]; static int g_qn;
static volatile LONG g_open;
#ifdef _WIN32
static SRWLOCK g_ql = SRWLOCK_INIT;
static void q_lock(void) { AcquireSRWLockExclusive(&g_ql); }
static void q_unlock(void) { ReleaseSRWLockExclusive(&g_ql); }
static void set_open(LONG v) { InterlockedExchange(&g_open, v); }
#else
static pthread_mutex_t g_ql = PTHREAD_MUTEX_INITIALIZER;
static void q_lock(void) { pthread_mutex_lock(&g_ql); }
static void q_unlock(void) { pthread_mutex_unlock(&g_ql); }
static void set_open(LONG v) { __atomic_store_n(&g_open, v, __ATOMIC_SEQ_CST); }
#endif

#define HOTKEY_ROW 1000   /* g_capture at or above this: the Shortcuts row (HK_* in rt.h) waiting for a key */
#define HOTKEY_N 10       /* HK_N in rt.h */
static volatile int g_capture = -1;

static void push(int type, int a, int b, float f) {
  q_lock();
  if (g_qn < 256) { g_q[g_qn].type = type; g_q[g_qn].a = a; g_q[g_qn].b = b; g_q[g_qn].f = f; g_qn++; }
  q_unlock();
}

static ImGuiKey vk_to_key(int vk) {
  switch (vk) {
    case VK_TAB: return ImGuiKey_Tab; case VK_LEFT: return ImGuiKey_LeftArrow; case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow; case VK_DOWN: return ImGuiKey_DownArrow; case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown; case VK_HOME: return ImGuiKey_Home; case VK_END: return ImGuiKey_End;
    case VK_DELETE: return ImGuiKey_Delete; case VK_BACK: return ImGuiKey_Backspace; case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ImGuiKey_Enter; case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_SHIFT: return ImGuiKey_LeftShift; case VK_CONTROL: return ImGuiKey_LeftCtrl; case VK_MENU: return ImGuiKey_LeftAlt;
  }
  return ImGuiKey_None;
}

extern "C" int menu_is_open(void) { return g_open != 0; }
extern "C" int menu_is_capturing(void) { return g_open != 0 && g_capture >= 0; }
extern "C" void menu_toggle(void) { if (g_open) g_capture = -1; set_open(!g_open); }
extern "C" void menu_key(int vk, int down) {
  if (vk == VK_ESCAPE) {
    if (down) {
      if (g_capture >= 0) g_capture = -1;
      else if (g_open) set_open(0);
    }
    return;
  }
  push(EV_KEY, vk, down, 0);
}
extern "C" void menu_char(unsigned c) { push(EV_CHAR, (int)c, 0, 0); }
extern "C" void menu_mouse_pos(int x, int y) { push(EV_MOUSE_POS, x, y, 0); }
extern "C" void menu_mouse_button(int b, int down) { push(EV_MOUSE_BTN, b, down, 0); }
extern "C" void menu_wheel(float d) { push(EV_WHEEL, 0, 0, d); }

/* game thread (video_poll): first pad's XInput bits + LT/RT (0x10000/0x20000) + left stick (0x40000..).
   View+Menu / Minus+Plus together toggles the menu. */
extern "C" void menu_pad(unsigned buttons, int connected) {
  static unsigned prev; static int combo;
  if (!connected) { if (prev && g_open) push(EV_PAD, 0, (int)prev, 0); prev = 0; return; }
  int both = (buttons & 0x0030) == 0x0030;
  if (both && !combo) { g_capture = -1; menu_toggle(); }
  combo = both;
  if (g_open && buttons != prev) push(EV_PAD, (int)buttons, (int)prev, 0);
  prev = buttons;
}

/* ---------------------------------------------------------------- settings helpers */
static int iv(const char* k, int def) { char d[16]; snprintf(d, sizeof d, "%d", def); return atoi(ini_value(k, d)); }
static float fv(const char* k, float def) { char d[16]; snprintf(d, sizeof d, "%g", def); return (float)atof(ini_value(k, d)); }
static void seti(const char* k, int v) { char s[16]; snprintf(s, sizeof s, "%d", v); ini_set_apply(k, s); }
static void setf(const char* k, float v) { char s[16]; snprintf(s, sizeof s, "%.2f", v); ini_set_apply(k, s); }

/* ---------------------------------------------------------------- themes & look (SuperstarsRecomp palette) */
struct Theme {
  const char* name;
  ImU32 accent;    /* focus borders, active indicators, gliding tab underline */
  ImU32 accent2;   /* secondary highlight, metrics labels */
  ImU32 text, text_dim, text_off;
  ImU32 panel;     /* main menu glass surface */
  ImU32 card;      /* description pane, toasts, metrics card */
  ImU32 good, warn, bad;
  bool rim_glow;   /* cosmic gold rim light (Jamboree / Superstars theme) */
};

static const Theme kThemes[] = {
  {"Jamboree",
   IM_COL32(255, 212, 71, 255),  IM_COL32(92, 225, 255, 255),
   IM_COL32(246, 249, 255, 255), IM_COL32(182, 198, 228, 255), IM_COL32(114, 132, 168, 255),
   IM_COL32(10, 18, 44, 242),    IM_COL32(15, 27, 62, 248),
   IM_COL32(74, 236, 146, 255),  IM_COL32(255, 212, 71, 255),  IM_COL32(255, 107, 129, 255), true},
  {"Obsidian",
   IM_COL32(244, 91, 147, 255),  IM_COL32(122, 200, 255, 255),
   IM_COL32(244, 246, 250, 255), IM_COL32(174, 180, 194, 255), IM_COL32(106, 112, 128, 255),
   IM_COL32(18, 20, 26, 244),    IM_COL32(25, 28, 36, 252),
   IM_COL32(74, 222, 128, 255),  IM_COL32(250, 204, 21, 255),  IM_COL32(248, 113, 113, 255), false},
  {"Cobalt",
   IM_COL32(79, 158, 255, 255),  IM_COL32(130, 217, 255, 255),
   IM_COL32(244, 247, 252, 255), IM_COL32(172, 184, 204, 255), IM_COL32(104, 116, 138, 255),
   IM_COL32(15, 20, 29, 244),    IM_COL32(22, 29, 42, 252),
   IM_COL32(74, 222, 128, 255),  IM_COL32(250, 204, 21, 255),  IM_COL32(248, 113, 113, 255), false},
  {"Emerald",
   IM_COL32(52, 211, 153, 255),  IM_COL32(124, 236, 196, 255),
   IM_COL32(243, 248, 246, 255), IM_COL32(170, 188, 180, 255), IM_COL32(102, 120, 112, 255),
   IM_COL32(16, 22, 20, 244),    IM_COL32(22, 32, 28, 252),
   IM_COL32(74, 222, 128, 255),  IM_COL32(250, 204, 21, 255),  IM_COL32(248, 113, 113, 255), false},
  {"Amber",
   IM_COL32(245, 158, 11, 255),  IM_COL32(252, 211, 77, 255),
   IM_COL32(248, 246, 242, 255), IM_COL32(188, 180, 168, 255), IM_COL32(120, 114, 104, 255),
   IM_COL32(21, 19, 17, 244),    IM_COL32(30, 27, 23, 252),
   IM_COL32(74, 222, 128, 255),  IM_COL32(250, 204, 21, 255),  IM_COL32(248, 113, 113, 255), false},
  {"Crimson",
   IM_COL32(239, 68, 68, 255),   IM_COL32(252, 165, 165, 255),
   IM_COL32(246, 246, 248, 255), IM_COL32(180, 180, 188, 255), IM_COL32(112, 112, 120, 255),
   IM_COL32(18, 18, 21, 244),    IM_COL32(26, 26, 32, 252),
   IM_COL32(74, 222, 128, 255),  IM_COL32(250, 204, 21, 255),  IM_COL32(248, 113, 113, 255), false},
};
static const int kThemeCount = (int)(sizeof kThemes / sizeof kThemes[0]);
static int g_theme_idx = 0;

static const Theme& th(void) { return kThemes[std::clamp(g_theme_idx, 0, kThemeCount - 1)]; }

static ImVec4 col4(ImU32 c, float a = -1.0f) {
  ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
  if (a >= 0.0f) v.w = a;
  return v;
}
static ImU32 fade(ImU32 c, float a = 1.0f) {
  float mul = std::clamp(a, 0.0f, 1.0f) * ImGui::GetStyle().Alpha;
  ImU32 alpha = (ImU32)(((c >> 24) & 0xFFu) * mul + 0.5f);
  if (alpha > 255u) alpha = 255u;
  return (c & 0x00FFFFFFu) | (alpha << 24);
}
static ImU32 mix(ImU32 a, ImU32 b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  ImVec4 A = ImGui::ColorConvertU32ToFloat4(a), B = ImGui::ColorConvertU32ToFloat4(b);
  return ImGui::ColorConvertFloat4ToU32(ImVec4(
      A.x + (B.x - A.x) * t, A.y + (B.y - A.y) * t, A.z + (B.z - A.z) * t, A.w + (B.w - A.w) * t));
}
static float smoothstep(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static float approach(float cur, float target, float rate) {
  float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
  float next = cur + (target - cur) * (1.0f - expf(-rate * dt));
  return fabsf(target - next) < 0.002f ? target : next;
}
static float eased(ImGuiID id, float target, float rate) {
  float* v = ImGui::GetStateStorage()->GetFloatRef(id, target);
  *v = approach(*v, target, rate);
  return *v;
}

static bool g_ready;
static float g_k = 1.0f;    /* height / 1080 scale factor (1.0 at 1080p) */
static float g_fs_body = 24.0f, g_fs_title = 34.0f;
static ImFont *g_font, *g_bold, *g_title;

static bool file_exists(const char* p) { FILE* f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

static void apply_style(float height) {
  static float made_k = -1.0f;
  static int made_theme = -1;
  float k = std::clamp(height / 1080.0f, 0.55f, 2.5f);
  if (fabsf(made_k - k) < 0.005f && made_theme == g_theme_idx) return;
  made_k = k; made_theme = g_theme_idx; g_k = k;
  g_fs_body = std::clamp(23.0f * k, 14.0f, 52.0f);
  g_fs_title = std::clamp(34.0f * k, 20.0f, 76.0f);
  const Theme& t = th();
  ImGui::StyleColorsDark();
  ImGuiStyle& st = ImGui::GetStyle();
  st.WindowRounding = 16; st.ChildRounding = 12; st.PopupRounding = 12; st.FrameRounding = 10; st.GrabRounding = 8;
  st.WindowPadding = ImVec2(32, 26); st.FramePadding = ImVec2(14, 8); st.ItemSpacing = ImVec2(14, 8);
  st.WindowBorderSize = 1; st.PopupBorderSize = 1; st.ChildBorderSize = 0;
  st.ScrollbarSize = 8; st.ScrollbarRounding = 8;
  ImVec4* c = st.Colors;
  c[ImGuiCol_WindowBg] = col4(t.panel);
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = col4(t.card, 0.98f);
  c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.09f);
  c[ImGuiCol_Text] = col4(t.text);
  c[ImGuiCol_TextDisabled] = col4(t.text_off);
  c[ImGuiCol_FrameBg] = col4(mix(t.panel, t.text, 0.06f), 1.0f);
  c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = col4(mix(t.panel, t.text, 0.11f), 1.0f);
  c[ImGuiCol_TextSelectedBg] = col4(t.accent, 0.35f);
  c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.14f);
  c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1, 1, 1, 0.26f);
  c[ImGuiCol_Button] = col4(mix(t.panel, t.text, 0.07f), 1.0f);
  c[ImGuiCol_ButtonHovered] = col4(mix(t.panel, t.text, 0.13f), 1.0f);
  c[ImGuiCol_ButtonActive] = col4(t.accent, 1.0f);
  st.ScaleAllSizes(k);
}

static void setup(int h) {
  IMGUI_CHECKVERSION(); ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = NULL; io.LogFilename = NULL;
  char font[512] = "", bold[512] = "";
#ifdef _WIN32
  char dir[MAX_PATH]; GetWindowsDirectoryA(dir, MAX_PATH);
  snprintf(font, sizeof font, "%s\\Fonts\\segoeui.ttf", dir);
  snprintf(bold, sizeof bold, "%s\\Fonts\\seguisb.ttf", dir);
#else
  static const char* const fonts[][2] = {
    {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/dejavu/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"}};
  for (auto& f : fonts) if (file_exists(f[0])) { snprintf(font, sizeof font, "%s", f[0]); snprintf(bold, sizeof bold, "%s", f[1]); break; }
#endif
  if (!file_exists(font)) *font = 0;
  if (!*font || !file_exists(bold)) snprintf(bold, sizeof bold, "%s", font);
  /* Bake once at high pixel size; ImGui 1.93 dynamically scales fonts cleanly via PushFont(f, size). */
  if (*font) {
    g_font = io.Fonts->AddFontFromFileTTF(font, 32.0f);
    g_bold = io.Fonts->AddFontFromFileTTF(bold, 32.0f);
    g_title = io.Fonts->AddFontFromFileTTF(bold, 48.0f);
  } else {
    g_font = g_bold = g_title = io.Fonts->AddFontDefault();
  }
  g_theme_idx = std::clamp(iv("menu_theme", 0), 0, kThemeCount - 1);
  apply_style((float)h);
  ImGui_ImplOpenGL3_Init("#version 430");
  g_ready = true;
}

/* ---------------------------------------------------------------- toast notifications (bottom-right) */
struct Notice { std::string text; double at; };
static std::deque<Notice> g_notices;
static double g_clock_s = 0.0;
static constexpr double kNoticeSec = 3.2;

static void notify(const char* text) {
  if (!text || !*text) return;
  for (auto& n : g_notices) if (n.text == text) { n.at = g_clock_s; return; }
  g_notices.push_back({text, g_clock_s});
  while (g_notices.size() > 3) g_notices.pop_front();
}

static bool notices_active(void) {
  while (!g_notices.empty() && g_clock_s - g_notices.front().at > kNoticeSec) g_notices.pop_front();
  return !g_notices.empty();
}

static void draw_notices(void) {
  if (!notices_active()) return;
  const float k = g_k, fs = g_fs_body * 0.88f, pad = 16.0f * k;
  const ImVec2 ds = ImGui::GetIO().DisplaySize;
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  float y = ds.y - 28.0f * k;
  for (auto it = g_notices.rbegin(); it != g_notices.rend(); ++it) {
    float age = (float)(g_clock_s - it->at);
    float in = smoothstep(age / 0.22f);
    float out = age > (float)(kNoticeSec - 0.5) ? 1.0f - smoothstep((age - (float)(kNoticeSec - 0.5)) / 0.5f) : 1.0f;
    float a = std::min(in, out);
    ImVec2 ts = g_font->CalcTextSizeA(fs, 600.0f * k, 600.0f * k, it->text.c_str());
    float w = ts.x + 2.0f * pad + 10.0f * k, h = ts.y + 1.6f * pad;
    float x = ds.x - 28.0f * k - w + (1.0f - in) * 40.0f * k;
    ImVec2 p0(x, y - h), p1(x + w, y);
    dl->AddRectFilled(p0, p1, fade(th().card, a * 0.96f), 10.0f * k);
    dl->AddRect(p0, p1, fade(IM_COL32(255, 255, 255, 28), a), 10.0f * k, 0, std::max(1.0f, k));
    dl->AddRectFilled(p0, ImVec2(p0.x + 5.0f * k, p1.y), fade(th().accent, a), 10.0f * k, ImDrawFlags_RoundCornersLeft);
    dl->AddText(g_font, fs, ImVec2(p0.x + pad + 5.0f * k, p0.y + 0.8f * pad), fade(th().text, a),
                it->text.c_str(), NULL, 600.0f * k);
    y -= h + 10.0f * k;
  }
}

/* ---------------------------------------------------------------- metrics overlay (SuperstarsRecomp style) */
static constexpr size_t kHistN = 300;
static std::array<float, kHistN> g_hist{};
static size_t g_hist_next = 0, g_hist_count = 0;

static void record_frame_ms(float ms) {
  if (ms <= 0.0f || ms > 1000.0f) return;
  g_hist[g_hist_next] = ms;
  g_hist_next = (g_hist_next + 1) % kHistN;
  if (g_hist_count < kHistN) g_hist_count++;
}

static void draw_metrics(void) {
  if (!iv("overlay_metrics", 0)) return;
  bool show_fps = iv("overlay_fps", 1) != 0;
  bool show_low = iv("overlay_low", 1) != 0;
  bool show_spd = iv("overlay_speed", 0) != 0;
  bool show_gr  = iv("overlay_graph", 1) != 0;
  if (!show_fps && !show_low && !show_spd && !show_gr) return;

  std::array<float, kHistN> samples{};
  size_t count = g_hist_count;
  size_t start = (g_hist_next + kHistN - count) % kHistN;
  for (size_t i = 0; i < count; ++i) samples[i] = g_hist[(start + i) % kHistN];

  double sum = 0.0;
  size_t recent = std::min<size_t>(count, 60);
  for (size_t i = count - recent; i < count; ++i) sum += samples[i];
  double fps = sum > 0.0 ? (double)recent * 1000.0 / sum : 0.0;

  double low = 0.0;
  if (count > 0) {
    std::vector<float> slow(samples.begin(), samples.begin() + (ptrdiff_t)count);
    std::sort(slow.begin(), slow.end(), std::greater<float>());
    size_t n = std::max<size_t>(1, (count + 99) / 100);
    double s = 0.0;
    for (size_t i = 0; i < n; ++i) s += slow[i];
    if (s > 0.0) low = (double)n * 1000.0 / s;
  }
  double target = iv("fps_limit", 60) == 30 ? 30.0 : 60.0;
  double speed = fps > 0.0 ? (fps / 60.0) * 100.0 : 0.0;

  const float k = g_k;
  const ImVec2 ds = ImGui::GetIO().DisplaySize;
  const float m = 16.0f * k;
  const int pos = std::clamp(iv("overlay_pos", 0), 0, 3);
  ImVec2 at((pos & 1) ? ds.x - m : m, (pos & 2) ? ds.y - m : m);
  ImGui::SetNextWindowPos(at, ImGuiCond_Always, ImVec2((pos & 1) ? 1.0f : 0.0f, (pos & 2) ? 1.0f : 0.0f));

  const Theme& t = th();
  ImGui::PushStyleColor(ImGuiCol_WindowBg, col4(t.panel, 0.84f));
  ImGui::PushStyleColor(ImGuiCol_Border, col4(t.accent, 0.28f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * k, 12.0f * k));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f * k);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12.0f * k, 3.0f * k));
  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f * k, 1.0f * k));
  const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::Begin("##metrics", NULL, wf)) {
    const float fs = g_fs_body * 0.82f;
    ImGui::PushFont(g_font, fs);
    auto rate = [&](double v) {
      return col4(v >= target * 0.95 ? t.good : v >= target * 0.75 ? t.warn : t.bad);
    };
    const ImVec4 name_c = col4(t.accent2), plain = col4(t.text);
    auto line = [&](const char* name, const ImVec4& col, const char* fmt, double v, const char* unit) {
      ImGui::TableNextColumn(); ImGui::TextColored(name_c, "%s", name);
      ImGui::TableNextColumn();
      ImGui::PushFont(g_bold, fs);
      ImGui::TextColored(col, fmt, v);
      ImGui::PopFont();
      if (*unit) { ImGui::SameLine(0, 5.0f * k); ImGui::TextColored(col4(t.text_off), "%s", unit); }
    };
    if (show_fps || show_low || show_spd) {
      if (ImGui::BeginTable("##m", 2, ImGuiTableFlags_SizingFixedFit)) {
        if (show_fps) line("FPS", rate(fps), "%.0f", fps, "");
        if (show_fps && fps > 0.0) line("Frame", plain, "%.1f", 1000.0 / fps, "ms");
        if (show_low) line("1% low", rate(low), "%.0f", low, "FPS");
        if (show_spd) line("Speed", speed >= 95.0 ? plain : col4(t.warn), "%.0f", speed, "%");
        ImGui::EndTable();
      }
    }
    if (show_gr && count > 1) {
      ImGui::Dummy(ImVec2(0, 3.0f * k));
      ImVec2 p = ImGui::GetCursorScreenPos(), gs(260.0f * k, 58.0f * k);
      ImGui::Dummy(gs);
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p, ImVec2(p.x + gs.x, p.y + gs.y), IM_COL32(255, 255, 255, 12), 6.0f * k);
      auto y_of = [&](float ms) { return p.y + gs.y - std::clamp(ms / 50.0f, 0.0f, 1.0f) * gs.y; };
      dl->AddLine(ImVec2(p.x, y_of(16.7f)), ImVec2(p.x + gs.x, y_of(16.7f)), IM_COL32(255, 255, 255, 36), 1.0f);
      dl->AddLine(ImVec2(p.x, y_of(33.3f)), ImVec2(p.x + gs.x, y_of(33.3f)), IM_COL32(255, 255, 255, 36), 1.0f);
      float dx = gs.x / (float)(kHistN - 1);
      float x0 = p.x + gs.x - dx * (float)(count - 1);
      std::array<ImVec2, kHistN> pts;
      for (size_t i = 0; i < count; ++i) {
        float x = x0 + dx * (float)i, y = y_of(samples[i]);
        pts[i] = ImVec2(x, y);
        ImU32 c = samples[i] > 33.4f ? ((t.bad & 0x00FFFFFFu) | (120u << 24))
                : samples[i] > 18.0f ? ((t.warn & 0x00FFFFFFu) | (90u << 24))
                                     : ((t.accent & 0x00FFFFFFu) | (36u << 24));
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + dx + 0.5f, p.y + gs.y), c);
      }
      dl->AddPolyline(pts.data(), (int)count, (t.accent & 0x00FFFFFFu) | (230u << 24), 0, std::max(1.0f, 1.5f * k));
    }
    ImGui::PopFont();
  }
  ImGui::End();
  ImGui::PopStyleVar(4);
  ImGui::PopStyleColor(2);
}

/* ---------------------------------------------------------------- navigation */
static int pad_line(int row) { return row < 14 ? row : row == 22 ? 14 : row == 23 ? 15 : -1; }

struct Nav { bool up, down, left, right, accept, back, prev_tab, next_tab; };
static Nav g_nav;
static bool g_pad_hints;
static unsigned g_pad_now;

static void drain(void) {
  ImGuiIO& io = ImGui::GetIO();
  bool typing = io.WantTextInput;
  static bool held[256];
  g_nav = Nav();
  q_lock();
  for (int i = 0; i < g_qn; i++) {
    Ev& e = g_q[i];
    switch (e.type) {
      case EV_KEY: {
        bool rep = held[e.a & 255]; held[e.a & 255] = e.b != 0;
        if (g_capture >= HOTKEY_ROW && e.b) {
          g_pad_hints = false;
          if (!rep && hotkey_set(g_capture - HOTKEY_ROW, e.a)) { g_capture = -1; notify("Shortcut updated."); }
          break;
        }
        if (g_capture >= 0 && e.b) {
          g_pad_hints = false;
          if (!rep && keybind_set(g_capture, e.a)) g_capture = -1;
          break;
        }
        ImGuiKey k = vk_to_key(e.a);
        if (k != ImGuiKey_None && (typing || !e.b)) io.AddKeyEvent(k, e.b != 0);
        if (e.a == VK_CONTROL) io.AddKeyEvent(ImGuiMod_Ctrl, e.b != 0);
        if (e.a == VK_SHIFT) io.AddKeyEvent(ImGuiMod_Shift, e.b != 0);
        if (!e.b || typing) break;
        g_pad_hints = false;
        switch (e.a) {
          case VK_UP: g_nav.up = true; break; case VK_DOWN: g_nav.down = true; break;
          case VK_LEFT: g_nav.left = true; break; case VK_RIGHT: g_nav.right = true; break;
          case VK_RETURN: case VK_SPACE: g_nav.accept = true; break;
          case 'Q': case VK_PRIOR: g_nav.prev_tab = true; break;
          case 'E': case VK_NEXT: case VK_TAB: g_nav.next_tab = true; break;
        }
        break;
      }
      case EV_CHAR: if (typing) io.AddInputCharacter((unsigned)e.a); break;
      case EV_MOUSE_POS: io.AddMousePosEvent((float)e.a, (float)e.b); break;
      case EV_MOUSE_BTN: g_pad_hints = false; io.AddMouseButtonEvent(e.a, e.b != 0); break;
      case EV_WHEEL: io.AddMouseWheelEvent(0, e.f); break;
      case EV_PAD: {
        unsigned now = (unsigned)e.a, hit = now & ~(unsigned)e.b;
        g_pad_now = now;
        if (hit) g_pad_hints = true;
        if (g_capture >= 0) {
          if (g_capture < HOTKEY_ROW) {
            int line = pad_line(g_capture), src = padbind_from_phys(hit & 0x3FFFF);
            if (line >= 0 && src >= 0) { padbind_set(line, src); g_capture = -1; }
          }
          break;
        }
        hit |= hit >> 18;   /* left stick moves like d-pad */
        if (hit & 0x0001) g_nav.up = true; if (hit & 0x0002) g_nav.down = true;
        if (hit & 0x0004) g_nav.left = true; if (hit & 0x0008) g_nav.right = true;
        if (hit & 0x1000) g_nav.accept = true; if (hit & 0x2000) g_nav.back = true;
        if (hit & 0x0100) g_nav.prev_tab = true; if (hit & 0x0200) g_nav.next_tab = true;
        break;
      }
    }
  }
  g_qn = 0;
  q_unlock();
}

static void pad_repeat(float dt) {
  static float held[4];
  bool* dir[4] = {&g_nav.up, &g_nav.down, &g_nav.left, &g_nav.right};
  for (int i = 0; i < 4; i++) {
    if (!(g_pad_now & ((1u << i) | (0x40000u << i)))) { held[i] = 0; continue; }
    held[i] += dt;
    if (held[i] > 0.4f) { held[i] -= 0.08f; *dir[i] = true; }
  }
}

/* ---------------------------------------------------------------- button glyphs & footer badges */
static void glyph(int kind, const char* label, int dir, float h = 0, ImU32 txt = 0) {
  if (h <= 0) h = ImGui::GetFrameHeight();
  if (!txt) txt = th().text;
  float fs = h * 0.52f;
  float w = kind == 1 ? h * 1.48f : kind == 5 ? fmaxf(h, g_bold->CalcTextSizeA(fs, FLT_MAX, 0, label).x + h * 0.56f) : h;
  ImVec2 p = ImGui::GetCursorScreenPos(), c(p.x + w * 0.5f, p.y + h * 0.5f);
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImU32 fill = fade(mix(th().panel, th().text, 0.14f)), edge = fade(mix(th().panel, th().text, 0.52f)), lit = fade(th().accent);
  float r = h * 0.44f;
  if (kind == 0 || kind == 2 || kind == 4) { float rr = kind == 2 ? r * 0.8f : r; d->AddCircleFilled(c, rr, fill); d->AddCircle(c, rr, edge, 0, 1.4f); }
  if (kind == 1) { d->AddRectFilled(ImVec2(p.x, p.y + h * 0.12f), ImVec2(p.x + w, p.y + h * 0.88f), fill, h * 0.3f); d->AddRect(ImVec2(p.x, p.y + h * 0.12f), ImVec2(p.x + w, p.y + h * 0.88f), edge, h * 0.3f, 0, 1.4f); }
  if (kind == 5) { d->AddRectFilled(ImVec2(p.x, p.y + h * 0.08f), ImVec2(p.x + w, p.y + h * 0.92f), fill, h * 0.2f); d->AddRect(ImVec2(p.x, p.y + h * 0.08f), ImVec2(p.x + w, p.y + h * 0.92f), edge, h * 0.2f, 0, 1.4f); }
  if (kind == 3) {
    float a = h * 0.16f, b = r;
    const ImVec2 arm[4][2] = {{ImVec2(c.x - a, c.y - b), ImVec2(c.x + a, c.y - a)}, {ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y + b)},
                              {ImVec2(c.x - b, c.y - a), ImVec2(c.x - a, c.y + a)}, {ImVec2(c.x + a, c.y - a), ImVec2(c.x + b, c.y + a)}};
    d->AddRectFilled(ImVec2(c.x - a, c.y - a), ImVec2(c.x + a, c.y + a), fill);
    for (int i = 0; i < 4; i++) d->AddRectFilled(arm[i][0], arm[i][1], i == dir || (dir < 0 && i < 2) ? lit : fill, 2);
    d->AddRect(ImVec2(c.x - a, c.y - b), ImVec2(c.x + a, c.y + b), edge, 2); d->AddRect(ImVec2(c.x - b, c.y - a), ImVec2(c.x + b, c.y + a), edge, 2);
  } else if (kind == 4 && dir >= 0) {
    static const float dx[4] = {0, 0, -1, 1}, dy[4] = {-1, 1, 0, 0};
    float t = r * 0.92f, s2 = r * 0.34f, x = c.x + dx[dir] * t, y = c.y + dy[dir] * t;
    d->AddTriangleFilled(ImVec2(x, y), ImVec2(x - dx[dir] * s2 - dy[dir] * s2, y - dy[dir] * s2 - dx[dir] * s2),
                         ImVec2(x - dx[dir] * s2 + dy[dir] * s2, y - dy[dir] * s2 + dx[dir] * s2), lit);
  } else if (kind == 4) d->AddCircle(c, r * 0.58f, lit, 0, 2);
  if (label && kind != 3) { ImVec2 ts = g_bold->CalcTextSizeA(fs, FLT_MAX, 0, label); d->AddText(g_bold, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), fade(txt), label); }
  ImGui::Dummy(ImVec2(w, h));
}

static const char* pad_label(int src, int kind) {
  static const char* const xb[16] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "View", "Menu", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "LS click", "RS click"};
  static const char* const ps[16] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "Share", "Options", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "L3", "R3"};
  static const char* const ns[16] = {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "-", "+", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "L stick click", "R stick click"};
  if (src < 0 || src > 15) return "";
  if (kind == 2 || kind == 3) return kind == 3 && src == 8 ? "Create" : ps[src];
  return kind == 4 ? ns[src] : xb[src];
}

static void pad_glyph(int src, int kind, float h) {
  ImVec2 p = ImGui::GetCursorScreenPos(), c(p.x + h * 0.5f, p.y + h * 0.5f);
  bool ps = kind == 2 || kind == 3;
  if (src < 4 && ps) {
    glyph(0, NULL, -1, h);
    ImDrawList* d = ImGui::GetWindowDrawList(); float r = h * 0.2f, t = 2.1f * g_k;
    if (src == 0) { ImU32 k = fade(IM_COL32(124, 178, 236, 255)); d->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), k, t); d->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), k, t); }
    if (src == 1) d->AddCircle(c, r * 1.08f, fade(IM_COL32(240, 112, 112, 255)), 20, t);
    if (src == 2) d->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), fade(IM_COL32(222, 140, 212, 255)), 0, 0, t);
    if (src == 3) d->AddTriangle(ImVec2(c.x, c.y - r * 1.15f), ImVec2(c.x + r * 1.1f, c.y + r * 0.85f), ImVec2(c.x - r * 1.1f, c.y + r * 0.85f), fade(IM_COL32(86, 212, 172, 255)), t);
  } else if (src < 4) {
    static const ImU32 xc[4] = {IM_COL32(110, 200, 80, 255), IM_COL32(232, 88, 84, 255), IM_COL32(70, 148, 232, 255), IM_COL32(244, 196, 50, 255)};
    glyph(0, pad_label(src, kind), -1, h, kind == 4 ? th().text : xc[src]);
  } else if (src < 8) glyph(1, pad_label(src, kind), -1, h);
  else if (src < 10) { if (kind == 4) glyph(2, pad_label(src, kind), -1, h); else glyph(5, pad_label(src, kind), -1, h); }
  else if (src < 14) glyph(3, NULL, src - 10, h);
  else glyph(4, src == 14 ? "L" : "R", -1, h);
}

static int g_test_pad;
static int pad_kind(void) { return g_test_pad ? g_test_pad : backend_pad_kind(); }

/* SuperstarsRecomp-style pill badge for footer hints */
struct FooterHint { const char* badge; const char* text; };
static float draw_badge(ImDrawList* dl, ImVec2 pos, float h, const char* label) {
  float fs = h * 0.62f;
  ImVec2 ts = g_bold->CalcTextSizeA(fs, FLT_MAX, 0, label);
  float w = std::max(h, ts.x + h * 0.6f);
  dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), fade(th().text), h * 0.5f);
  dl->AddText(g_bold, fs, ImVec2(pos.x + (w - ts.x) * 0.5f, pos.y + (h - ts.y) * 0.5f),
              fade((th().panel & 0x00FFFFFFu) | 0xFF000000u), label);
  return w;
}
static void draw_footer_hints(ImDrawList* dl, float cx, float cy, float h, const FooterHint* list, int n) {
  float fs = h * 0.78f, gap = h * 0.35f, spacing = h * 1.1f;
  float total = 0.0f;
  for (int i = 0; i < n; ++i) {
    float bw = 0.0f;
    if (list[i].badge) {
      ImVec2 ts = g_bold->CalcTextSizeA(h * 0.62f, FLT_MAX, 0, list[i].badge);
      bw = std::max(h, ts.x + h * 0.6f) + gap;
    }
    total += bw + g_font->CalcTextSizeA(fs, FLT_MAX, 0, list[i].text).x + (i + 1 < n ? (*list[i].text ? spacing : 0.0f) : 0.0f);
  }
  float x = cx - total * 0.5f;
  for (int i = 0; i < n; ++i) {
    if (list[i].badge) x += draw_badge(dl, ImVec2(x, cy - h * 0.5f), h, list[i].badge) + gap;
    ImVec2 ts = g_font->CalcTextSizeA(fs, FLT_MAX, 0, list[i].text);
    dl->AddText(g_font, fs, ImVec2(x, cy - ts.y * 0.5f), fade(th().text_dim), list[i].text);
    x += ts.x + (*list[i].text ? spacing : 0.0f);
  }
}

/* ---------------------------------------------------------------- two-pane option rows (SuperstarsRecomp style) */
static int g_tab, g_sel, g_row, g_nrows;
static bool g_moved;
static float g_capture_left;

namespace rows {

static std::string g_desc_hover, g_desc_focus, g_desc_shown, g_desc_first, g_note;
static float g_desc_alpha = 1.0f;
static bool g_next_disabled = false;
static int g_indent = 0;
static float g_left_ratio = 0.56f;

static std::string upper_ascii(const char* s) {
  std::string out;
  for (const unsigned char* p = (const unsigned char*)s; *p; ++p)
    out += (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : (char)*p;
  return out;
}

static void disable_next(void) { g_next_disabled = true; }
static void indent(int step) { g_indent = std::max(0, g_indent + step); }
static void page_note(const char* text) { g_note = text ? text : ""; }

static void begin(const char* id, float left_ratio = 0.56f) {
  static std::string last_page;
  if (last_page != id) { last_page = id; g_desc_shown.clear(); g_desc_alpha = 1.0f; }
  g_indent = 0; g_next_disabled = false; g_left_ratio = left_ratio;
  g_desc_hover.clear(); g_desc_focus.clear(); g_desc_first.clear(); g_note.clear();
  ImVec2 avail = ImGui::GetContentRegionAvail();
  ImGui::PushID(id);
  ImGui::BeginChild("##rows", ImVec2(avail.x * g_left_ratio, avail.y), ImGuiChildFlags_None);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 8.0f * g_k));
}

static void section(const char* title) {
  std::string t = upper_ascii(title);
  if (ImGui::GetCursorPosY() > 4.0f) ImGui::Dummy(ImVec2(0, 14.0f * g_k));
  ImGui::PushFont(g_bold, g_fs_body * 0.74f);
  ImGui::PushStyleColor(ImGuiCol_Text, col4(th().accent2));
  ImGui::TextUnformatted(t.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x;
  ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y - 2.0f * g_k), ImVec2(p.x + w, p.y - 2.0f * g_k),
                                      fade(IM_COL32(255, 255, 255, 20)), std::max(1.0f, g_k));
  ImGui::Dummy(ImVec2(0, 6.0f * g_k));
}

static void info_line(ImU32 c, const char* fmt, ...) {
  ImGui::PushTextWrapPos(0.0f);
  ImGui::PushStyleColor(ImGuiCol_Text, col4(c));
  va_list a; va_start(a, fmt); ImGui::TextWrappedV(fmt, a); va_end(a);
  ImGui::PopStyleColor();
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0, 2.0f * g_k));
}

/* Core row: rounded glass card, eased highlight + left accent bar, returns 2 (click/A), -1/+1 (left/right), or 0. */
static int base_row(const char* label, const char* value, bool changed, const char* desc,
                    bool arrows = false, bool pulse = false, ImU32 label_col = 0) {
  int i = g_row++;
  bool off = g_next_disabled; g_next_disabled = false;
  if (g_indent > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + g_indent * 24.0f * g_k);
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x, h = g_fs_body * 2.05f;
  if (i == g_sel && g_moved) {
    float top = ImGui::GetWindowPos().y, bot = top + ImGui::GetWindowHeight();
    if (p.y < top || p.y + h > bot) ImGui::SetScrollHereY(0.35f);
  }
  ImGui::PushID(i);
  bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, h));
  ImGuiID id = ImGui::GetItemID();
  ImGuiIO& io = ImGui::GetIO();
  bool hov = ImGui::IsItemHovered();
  if (hov && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) g_sel = i;
  if (clicked) g_sel = i;
  bool foc = (i == g_sel);
  if (foc && desc) g_desc_focus = desc;
  if (hov && desc) g_desc_hover = desc;
  if (g_desc_first.empty() && desc) g_desc_first = desc;

  int step = 0;
  if (!off) {
    if (clicked || (foc && g_nav.accept)) step = 2;
    if (foc && g_nav.left) step = -1;
    if (foc && g_nav.right) step = 1;
  }

  float t = eased(id + 1, (hov || foc) ? 1.0f : 0.0f, 22.0f);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float r = 10.0f * g_k, pad = 18.0f * g_k, fs = g_fs_body;
  ImVec2 q(p.x + w, p.y + h);
  dl->AddRectFilled(p, q, fade(mix(IM_COL32(255, 255, 255, 8), IM_COL32(255, 255, 255, 22), t)), r);
  ImU32 border = mix(IM_COL32(255, 255, 255, off ? 10 : 18),
                     off ? IM_COL32(255, 255, 255, 36) : th().accent, t * 0.78f);
  dl->AddRect(p, q, fade(border), r, 0, std::max(1.0f, g_k));
  if (t > 0.02f && !off) {
    float bh = h * (0.45f + 0.15f * t), by0 = p.y + (h - bh) * 0.5f;
    dl->AddRectFilled(ImVec2(p.x, by0), ImVec2(p.x + 3.5f * g_k, by0 + bh), fade(th().accent, t), 2.0f * g_k);
  }
  if (pulse) {
    float a = 0.18f + 0.14f * sinf((float)g_clock_s * 6.0f);
    dl->AddRectFilled(p, q, fade(th().accent, a), r);
  }

  float ty = p.y + (h - fs) * 0.5f;
  ImU32 lcol = off ? th().text_off : label_col ? label_col : th().text;
  dl->AddText(foc && !off ? g_bold : g_font, fs, ImVec2(p.x + pad, ty), fade(lcol), label);

  float right = q.x - pad;
  if (value && *value) {
    ImVec2 vs = g_font->CalcTextSizeA(fs, FLT_MAX, 0, value);
    if (arrows) {
      float aw = fs * 0.40f, gap = fs * 0.50f, cy = p.y + h * 0.5f;
      float rx = right - aw, lx = rx - gap - vs.x - gap - aw;
      ImU32 ac = off ? th().text_off : mix(mix(th().text_off, th().text_dim, 0.5f), th().accent, t);
      dl->AddTriangleFilled(ImVec2(lx, cy), ImVec2(lx + aw, cy - aw * 0.75f), ImVec2(lx + aw, cy + aw * 0.75f), fade(ac));
      dl->AddTriangleFilled(ImVec2(rx + aw, cy), ImVec2(rx, cy - aw * 0.75f), ImVec2(rx, cy + aw * 0.75f), fade(ac));
      if (clicked && !off) {
        float mx = io.MousePos.x;
        if (mx >= lx - gap && mx <= lx + aw + gap) step = -1;
        else if (mx >= rx - gap && mx <= rx + aw + gap) step = 1;
      }
      right = rx - gap;
    }
    float vx = right - vs.x;
    ImU32 vcol = off ? th().text_off : pulse ? th().accent : changed ? th().text : th().text_dim;
    dl->PushClipRect(ImVec2(p.x + w * 0.42f, p.y), ImVec2(right + 2.0f, q.y), true);
    dl->AddText(changed && !off ? g_bold : g_font, fs, ImVec2(vx, ty), fade(vcol), value);
    dl->PopClipRect();
  }
  ImGui::PopID();
  return step;
}

static bool toggle(const char* label, bool* v, bool def, const char* desc) {
  int s = base_row(label, *v ? "On" : "Off", *v != def, desc, false);
  if (!s) return false;
  bool nv = s == 2 ? !*v : (s > 0);
  if (nv == *v) return false;
  *v = nv;
  return true;
}

static bool ini_toggle(const char* label, const char* key, int def, const char* desc) {
  bool on = iv(key, def) != 0;
  if (toggle(label, &on, def != 0, desc)) { seti(key, on ? 1 : 0); return true; }
  return false;
}

static bool choice(const char* label, int* v, const char* const* names, int n, int def, const char* desc, bool wrap = true) {
  if (n <= 0) return false;
  int cur = (*v >= 0 && *v < n) ? *v : 0;
  int s = base_row(label, names[cur], cur != def, desc, true);
  if (!s) return false;
  int nv = cur + (s == 2 ? 1 : s);
  nv = wrap ? ((nv % n) + n) % n : std::clamp(nv, 0, n - 1);
  if (nv == cur) return false;
  *v = nv;
  return true;
}

static bool ini_combo(const char* label, const char* key, const char* const* names, const char* const* values,
                      int n, const char* def, const char* desc) {
  const char* cur = ini_value(key, def); int sel = 0, def_i = 0;
  for (int i = 0; i < n; i++) {
    if (!strcmp(def, values[i])) def_i = i;
    if (!strcmp(cur, values[i]) || (values[i][0] >= '0' && values[i][0] <= '9' && !strchr(values[i], ':') && atof(cur) == atof(values[i])))
      sel = i;
  }
  if (choice(label, &sel, names, n, def_i, desc)) { ini_set_apply(key, values[sel]); return true; }
  return false;
}

static bool integer(const char* label, int* v, int lo, int hi, int step, int def, const char* fmt, const char* desc) {
  char buf[48]; snprintf(buf, sizeof buf, fmt, *v);
  int s = base_row(label, buf, *v != def, desc, true);
  if (!s) return false;
  int nv = *v + (s == 2 ? step : s * step);
  if (s == 2 && nv > hi) nv = lo;
  nv = std::clamp(nv, lo, hi);
  if (nv == *v) return false;
  *v = nv;
  return true;
}

static bool action(const char* label, const char* value, const char* desc, bool pulse = false, ImU32 label_col = 0) {
  return base_row(label, value, false, desc, false, pulse, label_col) == 2;
}

/* Inline text input row matching the glass card aesthetic */
static bool text(const char* label, char* buf, int size, const char* desc) {
  int i = g_row++;
  bool off = g_next_disabled; g_next_disabled = false;
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x, h = g_fs_body * 2.15f;
  if (i == g_sel && g_moved) {
    float top = ImGui::GetWindowPos().y, bot = top + ImGui::GetWindowHeight();
    if (p.y < top || p.y + h > bot) ImGui::SetScrollHereY(0.35f);
  }
  ImGui::PushID(i);
  float iw = w * 0.44f;
  bool clicked = ImGui::InvisibleButton("##trow", ImVec2(w - iw - 14.0f * g_k, h));
  ImGuiID id = ImGui::GetItemID();
  ImGuiIO& io = ImGui::GetIO();
  bool hov = ImGui::IsItemHovered();
  if (hov && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) g_sel = i;
  if (clicked) g_sel = i;
  bool foc = (i == g_sel);
  if (foc && desc) g_desc_focus = desc;
  if (hov && desc) g_desc_hover = desc;
  if (g_desc_first.empty() && desc) g_desc_first = desc;

  float t = eased(id + 1, (hov || foc) ? 1.0f : 0.0f, 22.0f);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float r = 10.0f * g_k, pad = 18.0f * g_k;
  ImVec2 q(p.x + w, p.y + h);
  dl->AddRectFilled(p, q, fade(mix(IM_COL32(255, 255, 255, 8), IM_COL32(255, 255, 255, 22), t)), r);
  dl->AddRect(p, q, fade(mix(IM_COL32(255, 255, 255, 18), th().accent, t * 0.78f)), r, 0, std::max(1.0f, g_k));
  if (t > 0.02f && !off) {
    float bh = h * (0.45f + 0.15f * t), by0 = p.y + (h - bh) * 0.5f;
    dl->AddRectFilled(ImVec2(p.x, by0), ImVec2(p.x + 3.5f * g_k, by0 + bh), fade(th().accent, t), 2.0f * g_k);
  }
  dl->AddText(foc ? g_bold : g_font, g_fs_body, ImVec2(p.x + pad, p.y + (h - g_fs_body) * 0.5f), fade(th().text), label);

  ImGui::SetCursorScreenPos(ImVec2(q.x - iw - 12.0f * g_k, p.y + (h - ImGui::GetFrameHeight()) * 0.5f));
  if ((foc && g_nav.accept) || clicked) ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(iw);
  ImGui::PushStyleColor(ImGuiCol_Border, col4(foc ? th().accent : IM_COL32(255, 255, 255, 32)));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  bool ch = ImGui::InputText("##txt", buf, (size_t)size);
  if (ImGui::IsItemActivated()) g_sel = i;
  if (ImGui::IsItemHovered() && desc) g_desc_hover = desc;
  ImGui::PopStyleVar(); ImGui::PopStyleColor();
  ImGui::SetCursorScreenPos(ImVec2(p.x, q.y));
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::PopID();
  return ch;
}

static void end(void) {
  ImGui::PopStyleVar();
  ImGui::EndChild();
  std::string want = !g_desc_hover.empty() ? g_desc_hover
                   : !g_desc_focus.empty() ? g_desc_focus
                   : !g_desc_shown.empty() ? g_desc_shown
                   : g_desc_first;
  if (want != g_desc_shown) { g_desc_shown = want; g_desc_alpha = 0.0f; }
  g_desc_alpha = approach(g_desc_alpha, 1.0f, 16.0f);

  ImGui::SameLine(0, 0);
  ImVec2 p = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
  float gap = 22.0f * g_k;
  ImVec2 c0(p.x + gap, p.y), c1(p.x + avail.x, p.y + avail.y);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(c0, c1, fade(th().card, 0.58f), 12.0f * g_k);
  dl->AddRect(c0, c1, fade(IM_COL32(255, 255, 255, 20)), 12.0f * g_k, 0, std::max(1.0f, g_k));

  ImGui::SetCursorScreenPos(c0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * g_k, 22.0f * g_k));
  ImGui::BeginChild("##desc", ImVec2(c1.x - c0.x, c1.y - c0.y), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();

  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (1.0f - smoothstep(g_desc_alpha)) * 6.0f * g_k);
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * g_desc_alpha);
  ImGui::PushFont(g_font, g_fs_body * 1.02f);
  ImGui::PushStyleColor(ImGuiCol_Text, col4(th().text_dim));
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(g_desc_shown.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::PopStyleVar();

  if (!g_note.empty()) {
    ImGui::Dummy(ImVec2(0, 16.0f * g_k));
    ImVec2 lp = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(lp, ImVec2(lp.x + ImGui::GetContentRegionAvail().x, lp.y),
                                        fade(IM_COL32(255, 255, 255, 18)), std::max(1.0f, g_k));
    ImGui::Dummy(ImVec2(0, 12.0f * g_k));
    ImGui::PushFont(g_font, g_fs_body * 0.92f);
    ImGui::PushStyleColor(ImGuiCol_Text, col4(th().accent));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(g_note.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  ImGui::EndChild();
  ImGui::PopID();
}

}  // namespace rows

/* ---------------------------------------------------------------- tabs */
static const char* const RESTART_NOTE = "Applies the next time the game starts.";

static void tab_video(void) {
  rows::begin("##video");
  rows::section("Display");
  bool fs = backend_is_fullscreen() != 0;
  if (rows::toggle("Fullscreen", &fs, true, "Fill the whole screen. F11 or Alt+Enter also toggles it.")) {
    backend_request_fullscreen(fs ? 1 : 0);
    seti("fullscreen", fs ? 1 : 0);
  }
  if (!backend_can_topmost()) rows::disable_next();
  rows::ini_toggle("Always on top", "always_on_top", 0, "Keep the game window above other windows (Windows only).");
  {
    static const char* const dn[] = {"TV mode (1080p)", "Handheld mode (720p)"};
    static const char* const dv[] = {"1", "0"};
    if (rows::ini_combo("Console mode", "docked", dn, dv, 2, "1",
                        "TV mode renders at 1080p; handheld mode renders at 720p for lighter GPU load. Applies on next launch."))
      notify(RESTART_NOTE);
  }
  {
    static const char* const arn[] = {"16:9 (console)", "16:10", "21:9", "32:9", "Window's shape"};
    static const char* const arv[] = {"16:9", "16:10", "21:9", "32:9", "window"};
    const char* cur = ini_value("aspect_ratio", "16:9"); int sel = 0;
    for (int i = 0; i < 5; i++) if (!strcmp(cur, arv[i])) sel = i;
    if (rows::choice("Aspect ratio", &sel, arn, 5, 0,
                     "21:9 and 32:9 widen the camera on ultrawide displays; Window's shape fills the window. Applies live."))
      ini_set_apply("aspect_ratio", arv[sel]);
    rows::indent(1);
    if (sel == 0) rows::disable_next();
    rows::ini_toggle("Widescreen HUD", "wide_hud", 1,
                     "On keeps the HUD and menus centred at 16:9 proportions. Off stretches them to the edges.");
    rows::indent(-1);
  }

  rows::section("Image");
  {
    struct GfxPreset { const char* res; int dyn; const char* af; int shadows; };
    static const GfxPreset kPresets[4] = {
      {"0.75", 1, "2",  0},  /* Low */
      {"1",    0, "8",  1},  /* Balanced */
      {"1.5",  0, "16", 1},  /* High */
      {"2",    0, "16", 1},  /* Ultra (4K) */
    };
    static const char* const pn[] = {"Low (Performance)", "Balanced (1080p)", "High (1620p)", "Ultra (4K)", "Custom"};
    float cur_r = fv("resolution", 1.0f); int cur_dyn = iv("dynamic_resolution", 0), cur_af = iv("anisotropic_filtering", 0), cur_sh = iv("shadows", 1);
    int preset = 4;
    for (int i = 0; i < 4; i++) {
      if (fabsf(cur_r - (float)atof(kPresets[i].res)) < 0.01f && cur_dyn == kPresets[i].dyn &&
          cur_af == atoi(kPresets[i].af) && cur_sh == kPresets[i].shadows) { preset = i; break; }
    }
    int chosen = preset;
    if (rows::choice("Graphics preset", &chosen, pn, preset == 4 ? 5 : 4, 1,
                     "One-click quality profiles combining resolution, dynamic scaling, anisotropic filtering, and shadows. Applies live.")) {
      if (chosen >= 0 && chosen < 4) {
        ini_set_apply("resolution", kPresets[chosen].res);
        seti("dynamic_resolution", kPresets[chosen].dyn);
        ini_set_apply("anisotropic_filtering", kPresets[chosen].af);
        seti("shadows", kPresets[chosen].shadows);
        notify("Graphics preset applied.");
      }
    }
  }
  {
    static const char* const rn[] = {"25%", "50%", "75%", "100% (native)", "125%", "150%", "200% (4K)", "250%", "300%", "400%"};
    static const char* const rv[] = {"0.25", "0.5", "0.75", "1", "1.25", "1.5", "2", "2.5", "3", "4"};
    rows::ini_combo("Internal resolution", "resolution", rn, rv, 10, "1",
                    "3D render scale relative to console resolution (1080p x 200% = 4K). Applies immediately.");
  }
  bool dyn = iv("dynamic_resolution", 0) != 0;
  if (rows::toggle("Dynamic resolution", &dyn, false,
                   "Automatically lowers internal resolution under heavy load to maintain 60 FPS."))
    seti("dynamic_resolution", dyn ? 1 : 0);
  rows::indent(1);
  if (!dyn) rows::disable_next();
  {
    int m = (int)(fv("dynamic_resolution_min", 0.6f) * 100.0f + 0.5f);
    if (rows::integer("Minimum resolution", &m, 25, 100, 5, 60, "%d%%",
                      "Lowest render scale dynamic resolution is allowed to drop to."))
      setf("dynamic_resolution_min", m / 100.0f);
  }
  rows::indent(-1);
  {
    static const char* const an[] = {"Game default", "2x", "4x", "8x", "16x"};
    static const char* const av[] = {"0", "2", "4", "8", "16"};
    rows::ini_combo("Anisotropic filtering", "anisotropic_filtering", an, av, 5, "0",
                    "Keeps floors, paths, and boards sharp at oblique angles. 16x has negligible cost on desktop GPUs.");
  }
  rows::ini_toggle("Shadows", "shadows", 1, "Disabling shadow maps improves performance on integrated or low-end GPUs.");

  rows::section("Loading");
  if (rows::ini_toggle("Disk texture cache", "texture_cache", 1,
                       "Saves converted ASTC textures to disk so repeated loads are much faster. Applies on next launch."))
    notify(RESTART_NOTE);
  rows::ini_toggle("Background shader compile", "shader_thread", 1,
                   "Compiles shaders off the render thread to reduce hitches when new effects appear.");

  rows::section("Frame pacing");
  {
    static const char* const fn[] = {"60 fps (console)", "30 fps", "90 fps", "120 fps", "Unlimited"};
    static const char* const fvv[] = {"60", "30", "90", "120", "0"};
    rows::ini_combo("FPS limit", "fps_limit", fn, fvv, 5, "60",
                    "60 matches console pacing. 30 renders every other frame at normal game speed.");
  }
  {
    static const char* const lfn[] = {"Off", "Up to 60 (smooth dips)", "120 (x2 smoother)"};
    int sel = !strcmp(ini_value("lsfg", "1"), "0") ? 0 : atoi(ini_value("lsfg_target", "60")) >= 120 ? 2 : 1;
    if (rows::choice("Frame generation", &sel, lfn, 3, 1,
                     "Inserts generated frames using your own Lossless.dll while keeping gameplay at 60 Hz. Automatically pauses in online play.")) {
      ini_set_apply("lsfg", sel ? "1" : "0");
      if (sel) { ini_set_apply("lsfg_target", sel == 2 ? "120" : "60"); ini_set_apply("lsfg_multiplier", "2"); }
    }
  }
  rows::ini_toggle("Force V-Sync", "forced_vsync", 0, "Prevents screen tearing; may reduce FPS on weaker GPUs.");

  rows::section("Reset");
  if (rows::action("Reset Video settings", "", "Restores Video options to their defaults.")) {
    seti("docked", 1); ini_set_apply("aspect_ratio", "16:9"); seti("wide_hud", 1);
    ini_set_apply("resolution", "1"); seti("dynamic_resolution", 0); setf("dynamic_resolution_min", 0.6f);
    ini_set_apply("anisotropic_filtering", "0"); seti("shadows", 1); seti("texture_cache", 1);
    seti("shader_thread", 1); ini_set_apply("fps_limit", "60"); seti("forced_vsync", 0);
    seti("always_on_top", 0); ini_set_apply("lsfg", "1"); ini_set_apply("lsfg_target", "60");
    notify("Video settings reset.");
  }

  float vm = 0; int sw = 0, sh = 0; gpu_gl_res_info(&vm, &sw, &sh);
  if (sw > 0 && sh > 0) {
    float f = fv("resolution", 1.0f);
    char note[160];
    snprintf(note, sizeof note, "Rendering 3D scene at %d x %d%s", (int)(sw * f + 0.5f), (int)(sh * f + 0.5f),
             vm > 1.0f && f > vm + 0.01f ? " (capped by free VRAM)" : "");
    rows::page_note(note);
  }
  rows::end();
}

static void tab_audio(void) {
  rows::begin("##audio");
  rows::section("Audio");
  int vol = iv("volume", 100);
  if (rows::integer("Game volume", &vol, 0, 100, 5, 100, "%d%%", "Master volume for all game audio. Applies immediately."))
    seti("volume", vol);
  rows::ini_toggle("Mute audio", "mute", 0, "Silences the game without changing your volume level.");
  rows::ini_toggle("Smooth audio slowdown", "audio_slowdown", 1,
                   "When the PC cannot maintain 60 FPS, smoothly stretches audio instead of crackling or dropping samples.");

  rows::section("Reset");
  if (rows::action("Reset Audio settings", "", "Restores Audio options to their defaults.")) {
    seti("volume", 100); seti("mute", 0); seti("audio_slowdown", 1);
    notify("Audio settings reset.");
  }
  rows::end();
}

static const struct { int kind; const char* label; int dir; const char* name; } KEYS[] = {
  {0, "A", -1, "A"}, {0, "B", -1, "B"}, {0, "X", -1, "X"}, {0, "Y", -1, "Y"}, {1, "L", -1, "L"}, {1, "R", -1, "R"},
  {1, "ZL", -1, "ZL"}, {1, "ZR", -1, "ZR"}, {2, "+", -1, "+ (Plus)"}, {2, "-", -1, "- (Minus)"},
  {3, NULL, 0, "D-pad up"}, {3, NULL, 1, "D-pad down"}, {3, NULL, 2, "D-pad left"}, {3, NULL, 3, "D-pad right"},
  {4, "L", 0, "Left stick up"}, {4, "L", 1, "Left stick down"}, {4, "L", 2, "Left stick left"}, {4, "L", 3, "Left stick right"},
  {4, "R", 0, "Right stick up"}, {4, "R", 1, "Right stick down"}, {4, "R", 2, "Right stick left"}, {4, "R", 3, "Right stick right"},
  {4, "L", -1, "Left stick click"}, {4, "R", -1, "Right stick click"}};

static void tab_controls(void) {
  rows::begin("##controls", 0.64f);
  int kind = pad_kind();
  rows::section("Controller");
  static const char* const pn[] = {"By label (Xbox / PS)", "By position (Nintendo)"};
  int lay = iv("pad_buttons", 0) == 1 ? 1 : 0;
  if (rows::choice("Face button layout", &lay, pn, 2, 0,
                   "By label maps Xbox A / PS Cross to Switch A. By position uses Nintendo's physical layout (right = A, bottom = B). Changing this resets controller bindings.")) {
    seti("pad_buttons", lay); padbind_reset(); notify("Button layout updated.");
  }
  rows::ini_toggle("Local multiplayer", "multi_controller", 1,
                   "On assigns each connected controller to its own player (1-8). Off routes every controller to Player 1.");
  bool joycon = hid_get_single() != 0;
  if (rows::toggle("Single Joy-Con mode (motion)", &joycon, false,
                   "Required for motion minigames. Right stick (or IJKL) tilts; RS click (or O) shakes. F9 also toggles it.")) {
    hid_set_single(joycon ? 1 : 0);
    seti("single_joycon", joycon ? 1 : 0);
  }

  static const char* const kn[] = {"Controller (none)", "Xbox", "PlayStation 4", "PlayStation 5", "Switch"};
  rows::section("Button bindings");
  {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = g_fs_body * 0.80f;
    dl->AddText(g_bold, fs, ImVec2(p.x + 14.0f * g_k, p.y), fade(th().text_off), "Switch");
    dl->AddText(g_bold, fs, ImVec2(p.x + w * 0.40f, p.y), fade(th().text_off), "Keyboard");
    dl->AddText(g_bold, fs, ImVec2(p.x + w * 0.67f, p.y), fade(th().text_off), kn[kind >= 0 && kind <= 4 ? kind : 1]);
    ImGui::Dummy(ImVec2(0, fs + 4.0f * g_k));
  }

  int n = keybind_count();
  if (n > (int)(sizeof KEYS / sizeof KEYS[0])) n = (int)(sizeof KEYS / sizeof KEYS[0]);
  for (int i = 0; i < n; i++) {
    int line = pad_line(i);
    int idx = g_row++;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = g_fs_body * 2.0f;
    if (idx == g_sel && g_moved) {
      float top = ImGui::GetWindowPos().y, bot = top + ImGui::GetWindowHeight();
      if (p.y < top || p.y + h > bot) ImGui::SetScrollHereY(0.35f);
    }
    ImGui::PushID(idx);
    bool clicked = ImGui::InvisibleButton("##bind", ImVec2(w, h));
    ImGuiID id = ImGui::GetItemID();
    ImGuiIO& io = ImGui::GetIO();
    bool hov = ImGui::IsItemHovered();
    if (hov && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) g_sel = idx;
    if (clicked) g_sel = idx;
    bool foc = (idx == g_sel);
    const char* desc = line >= 0 ? "Select and press any keyboard key or controller button to rebind. Esc cancels."
                                 : "Select and press any keyboard key to rebind. Analog sticks on controllers always work natively.";
    if (foc) rows::g_desc_focus = desc;
    if (hov) rows::g_desc_hover = desc;
    if (clicked || (foc && g_nav.accept)) g_capture = (g_capture == i) ? -1 : i;

    float t = eased(id + 1, (hov || foc) ? 1.0f : 0.0f, 22.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float r = 10.0f * g_k;
    ImVec2 q(p.x + w, p.y + h);
    dl->AddRectFilled(p, q, fade(mix(IM_COL32(255, 255, 255, 8), IM_COL32(255, 255, 255, 22), t)), r);
    dl->AddRect(p, q, fade(mix(IM_COL32(255, 255, 255, 16), th().accent, t * 0.78f)), r, 0, std::max(1.0f, g_k));
    if (t > 0.02f) {
      float bh = h * (0.45f + 0.15f * t), by0 = p.y + (h - bh) * 0.5f;
      dl->AddRectFilled(ImVec2(p.x, by0), ImVec2(p.x + 3.5f * g_k, by0 + bh), fade(th().accent, t), 2.0f * g_k);
    }
    if (g_capture == i) {
      float a = 0.18f + 0.14f * sinf((float)g_clock_s * 6.0f);
      dl->AddRectFilled(p, q, fade(th().accent, a), r);
    }

    ImVec2 back = ImGui::GetCursorScreenPos();
    float gh = h * 0.62f, gy = p.y + (h - gh) * 0.5f, ty = p.y + (h - g_fs_body) * 0.5f;
    float c1 = p.x + w * 0.40f, c2 = p.x + w * 0.67f;
    ImGui::SetCursorScreenPos(ImVec2(p.x + 14.0f * g_k, gy));
    glyph(KEYS[i].kind, KEYS[i].label, KEYS[i].dir, gh);
    dl->AddText(foc ? g_bold : g_font, g_fs_body * 0.94f, ImVec2(p.x + 14.0f * g_k + gh * 1.65f, ty),
                fade(foc ? th().text : th().text_dim), KEYS[i].name);

    if (g_capture == i) {
      char buf[96];
      snprintf(buf, sizeof buf, "%s (%d)", line >= 0 ? "Press a key or pad button..." : "Press a key...", (int)g_capture_left + 1);
      dl->AddText(g_bold, g_fs_body * 0.92f, ImVec2(c1, ty), fade(th().accent), buf);
    } else {
      const char* k = keybind_get(i); char keys[64]; snprintf(keys, sizeof keys, "%s", k);
      float x = c1;
      dl->PushClipRect(ImVec2(c1, p.y), ImVec2(c2 - 10.0f * g_k, q.y), true);
      if (!*keys) dl->AddText(g_font, g_fs_body * 0.9f, ImVec2(x, ty), fade(th().text_off), "(none)");
      for (char* st = keys; *st;) {
        char* e = strchr(st, ','); size_t l = e ? (size_t)(e - st) : strlen(st);
        char one[24]; snprintf(one, sizeof one, "%.*s", (int)l, st); char* o = one; while (*o == ' ') o++;
        if (*o) { ImGui::SetCursorScreenPos(ImVec2(x, gy)); glyph(5, o, -1, gh); x = ImGui::GetItemRectMax().x + 6.0f * g_k; }
        if (!e) break; st = e + 1;
      }
      dl->PopClipRect();

      dl->PushClipRect(ImVec2(c2, p.y), ImVec2(q.x - 10.0f * g_k, q.y), true);
      ImGui::SetCursorScreenPos(ImVec2(c2, gy));
      if (line >= 0) {
        int src = padbind_src(line); pad_glyph(src, kind, gh);
        dl->AddText(g_font, g_fs_body * 0.90f, ImVec2(ImGui::GetItemRectMax().x + 8.0f * g_k, ty), fade(th().text), pad_label(src, kind));
      } else {
        glyph(4, i < 18 ? "L" : "R", -1, gh);
        dl->AddText(g_font, g_fs_body * 0.88f, ImVec2(ImGui::GetItemRectMax().x + 8.0f * g_k, ty), fade(th().text_off),
                    i < 18 ? "Left stick" : "Right stick");
      }
      dl->PopClipRect();
    }
    ImGui::SetCursorScreenPos(back);
    ImGui::PopID();
  }
  if (rows::action("Reset keys and controller buttons", "",
                   "Restores default keyboard and controller bindings for the selected button layout.")) {
    keybind_reset(); padbind_reset(); g_capture = -1; notify("Controls reset.");
  }

#ifdef _WIN32
  rows::section("Mouse");
  bool mrs = iv("mouse_right_stick", 0) != 0;
  if (rows::toggle("Mouse moves right stick", &mrs, false,
                   "Uses the mouse to turn the camera while focused. IJKL still works either way."))
    seti("mouse_right_stick", mrs ? 1 : 0);
  {
    static const char* const mi[] = {"Normal", "Invert X", "Invert Y", "Invert both"};
    int inv = iv("mouse_invert", 0) & 3;
    if (!mrs) rows::disable_next();
    if (rows::choice("Mouse direction", &inv, mi, 4, 0, "Inverts horizontal or vertical mouse camera movement."))
      seti("mouse_invert", inv);
    int sens = (int)(fv("mouse_sensitivity", 1.0f) * 100.0f + 0.5f);
    if (!mrs) rows::disable_next();
    if (rows::integer("Mouse sensitivity", &sens, 10, 500, 10, 100, "%d%%", "Mouse speed on the right stick."))
      setf("mouse_sensitivity", sens / 100.0f);
  }
#endif

  rows::section("Shortcuts");
  for (int a = 0; a < HOTKEY_N; a++) {
    int idx = HOTKEY_ROW + a;
    const char* k = hotkey_name(hotkey_vk(a));
    char v[64];
    if (g_capture == idx) snprintf(v, sizeof v, "Press a key... (%d)", (int)g_capture_left + 1);
    else snprintf(v, sizeof v, "%s", k ? k : "(none)");
    const char* desc = a == 0 ? "Opens and closes this Quick Settings menu (default: F1). Press F1-F12, Insert, Delete, Home, End, PageUp/Down, Pause, or ScrollLock."
                              : "Select, then press F1-F12, Insert, Delete, Home, End, PageUp/Down, Pause, or ScrollLock. Esc cancels.";
    if (rows::action(hotkey_label(a), v, desc, g_capture == idx))
      g_capture = (g_capture == idx) ? -1 : idx;
  }
  if (rows::action("Reset shortcuts", "", "Restores F1 menu, F3 screenshot, F4 FPS limit, F5 trace, F6 record, F7 capture, F8 fast-forward, F9 Joy-Con, F10 normal speed, F11 fullscreen.")) {
    hotkey_reset(); g_capture = -1; notify("Shortcuts reset.");
  }

  rows::page_note(lay ? "Nintendo layout: A right (Xbox B / PS Circle), B bottom (Xbox A / PS Cross)."
                      : "Xbox / PS layout: A bottom (Xbox A / PS Cross), B right (Xbox B / PS Circle).");
  rows::end();
}

static void tab_online(void) {
  rows::begin("##online");
  rows::section("Online play");
  bool on = iv("online", 0) != 0;
  if (rows::toggle("Online", &on, false,
                   "Play with friends over ZeroTier, Hamachi, Radmin VPN, Tailscale, or LAN (no central server). Turning it on applies live; turning it off applies on restart.")) {
    seti("online", on ? 1 : 0);
    if (on) online_on(); else notify("Online turns off after restarting the game.");
  }
  static char host[64], nick[32]; static int role = -1;
  if (role < 0) {
    snprintf(host, sizeof host, "%s", ini_value("online_host", ""));
    role = !strcmp(host, "auto") ? 2 : *host ? 1 : 0;
    if (role == 2) *host = 0;
    snprintf(nick, sizeof nick, "%s", ini_value("nickname", "Player"));
  }

  rows::section("Players on the network");
  {
    static char pn[16][32], pip[16][20]; static int ph[16]; static unsigned short pp[16];
    int np = lan_lobby_list(pn, pip, ph, pp, 16);
    if (!on) rows::info_line(th().text_off, "Turn Online on to discover players on your network.");
    else if (!np) rows::info_line(th().text_off, "No other OpenJamboree players seen on the network yet.");
    for (int i = 0; i < np; i++) {
      char l[96], v[64];
      snprintf(l, sizeof l, "%s%s", ph[i] == 1 ? "Join " : "", pn[i]);
      snprintf(v, sizeof v, "%s  %s", ph[i] == 1 ? "hosting" : ph[i] == 2 ? "deciding" : "waiting", pip[i]);
      if (ph[i] == 1) {
        if (rows::action(l, v, "Connect to this player's host directly.")) {
          snprintf(host, sizeof host, "%s", pip[i]); role = 1;
          ini_set_apply("online_host", host); seti("online_port", pp[i]);
          notify("Host selected.");
        }
      } else {
        rows::disable_next();
        rows::action(pn[i], v, "Another player currently on your network.");
      }
    }
  }

  rows::section("Connection");
  {
    static const char* const rn[] = {"Automatic", "I host", "Join by IP"};
    static const int rv[] = {2, 0, 1};
    int rs = role == 2 ? 0 : role == 0 ? 1 : 2;
    if (rows::choice("Who hosts", &rs, rn, 3, 0,
                     "Automatic joins an active host or elects one automatically among peers. Choose 'I host' or 'Join by IP' to override.")) {
      role = rv[rs];
      if (role == 2) { ini_set_apply("online_host", "auto"); lan_reach_check(); }
      else if (role == 0) { ini_set_apply("online_host", ""); if (on) online_server_start(); }
      else ini_set_apply("online_host", host);
    }
    if (role == 1 && rows::text("Host IP", host, sizeof host, "The host's private IP on ZeroTier, Hamachi, Radmin, Tailscale, or LAN."))
      ini_set_apply("online_host", host);
    if (rows::text("Nickname", nick, sizeof nick, "Display name shown to other players in the network list."))
      ini_set_apply("nickname", *nick ? nick : "Player");
  }

  rows::section("Network adapter");
  static char labels[16][128], ips[16][20]; static int n = -1;
  if (n < 0) n = lan_menu_ifaces(labels, ips, 16);
  const char* names[17]; names[0] = "Automatic"; for (int i = 0; i < n; i++) names[i + 1] = labels[i];
  const char* cur = ini_value("lan_interface", ""); int sel = 0;
  for (int i = 0; i < n; i++) if (*cur && !strcmp(cur, ips[i])) sel = i + 1;
  if (rows::choice("Adapter", &sel, names, n + 1, 0,
                   "Automatic follows the route to your host/friend or prefers virtual LAN adapters. Pick one to override."))
    ini_set_apply("lan_interface", sel ? ips[sel - 1] : "");
  if (rows::action("Rescan adapters", "", "Refresh the list after starting ZeroTier, Hamachi, Tailscale, or another VPN.")) {
    n = lan_menu_ifaces(labels, ips, 16); notify("Network adapters refreshed.");
  }
  static char peers[256]; static int peers_init;
  if (!peers_init) { snprintf(peers, sizeof peers, "%s", ini_value("lan_peers", "")); peers_init = 1; }
  if (rows::text("Friends' IPs", peers, sizeof peers,
                 "Optional comma-separated peer IPs for non-broadcast VPNs (Tailscale, WireGuard). Applies on restart."))
    ini_set_apply("lan_peers", peers);

  rows::section("Diagnostics");
  unsigned ip = lan_ip();
  char note[512]; int nlen = 0;
  nlen += snprintf(note + nlen, sizeof note - nlen, "Status: %s\nAdapter: %s %s (%u.%u.%u.%u)",
                   on ? "Online ON" : "Online OFF", lan_if_kind_name(), lan_if_name(),
                   ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
  if (lan_off_host_net())
    nlen += snprintf(note + nlen, sizeof note - nlen, "\nWarning: host is outside this adapter's subnet.");
  if (lan_if_nobc() && !*peers)
    nlen += snprintf(note + nlen, sizeof note - nlen, "\nTip: this network has no broadcast; add a friend's IP above.");

  if (role == 0 || (role == 2 && lan_auto_hosting())) {
    nlen += snprintf(note + nlen, sizeof note - nlen, "\nRole: Hosting (%u.%u.%u.%u)",
                     ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
#ifdef _WIN32
    int fw = lan_firewall_state();
    if (fw == -2) lan_firewall_check();
    const char* fws = fw == 1 ? "Allowed" : fw < -1 ? "Checking..." : fw == 0 ? "Blocked" : "Unknown";
    if (fw == 1 || fw < -1) {
      rows::disable_next();
      rows::action("Windows Firewall", fws, "Checks whether Windows Firewall permits incoming connections on Public/ZeroTier networks.");
    } else if (rows::action("Allow game in Windows Firewall", fws,
                            "Prompts for administrator permission to allow OpenJamboree on all network profiles (including ZeroTier Public).")) {
      lan_firewall_fix();
    }
#else
    nlen += snprintf(note + nlen, sizeof note - nlen, "\nFirewall: allow TCP 47443 and UDP 3478, 10025, 10125, 47450.");
#endif
  } else {
    char rip[20] = ""; unsigned short rp = 0; int st = lan_reach_state(rip, &rp);
    const char* st_txt = st == 1 ? "Host answers" : st == -1 ? "Testing..." : strcmp(rip, "0.0.0.0") ? "No answer" : "No host found";
    if (st == 1) nlen += snprintf(note + nlen, sizeof note - nlen, "\nHost reachable: %s:%u", rip, rp);
    else if (st == 0 && strcmp(rip, "0.0.0.0")) nlen += snprintf(note + nlen, sizeof note - nlen, "\nHost %s:%u did not answer.", rip, rp);
    if (!on || st == -1) rows::disable_next();
    if (rows::action("Test connection to host", st_txt, "Probes the host's server port to verify connectivity."))
      lan_reach_check();
  }
  rows::page_note(note);
  rows::end();
}

static void tab_overlay(void) {
  rows::begin("##overlay");
  rows::section("Performance overlay");
  bool on = iv("overlay_metrics", 0) != 0;
  if (rows::toggle("Metrics overlay", &on, false,
                   "Displays a translucent performance card in a corner of the screen (FPS, 1% lows, speed, and frametime graph)."))
    seti("overlay_metrics", on ? 1 : 0);
  rows::indent(1);
  if (!on) rows::disable_next();
  rows::ini_toggle("FPS & frame time", "overlay_fps", 1, "Average frames per second and frame time over the last 60 frames.");
  if (!on) rows::disable_next();
  rows::ini_toggle("1% lows", "overlay_low", 1, "Frame rate of the slowest 1% of the last 300 frames — highlights stutter.");
  if (!on) rows::disable_next();
  rows::ini_toggle("Game speed", "overlay_speed", 0, "Current emulation speed relative to the 60 FPS console target.");
  if (!on) rows::disable_next();
  rows::ini_toggle("Frametime graph", "overlay_graph", 1, "Live 300-frame timeline (0-50 ms) with 16.7 ms and 33.3 ms reference lines.");
  rows::indent(-1);
  {
    static const char* const pos_names[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
    int pos = std::clamp(iv("overlay_pos", 0), 0, 3);
    if (!on) rows::disable_next();
    if (rows::choice("Overlay position", &pos, pos_names, 4, 0, "Screen corner where the performance overlay card sits."))
      seti("overlay_pos", pos);
  }

  rows::section("Classic counter");
  rows::ini_toggle("Simple OpenGL FPS counter", "show_fps", 0,
                   "Minimal bitmap FPS counter in the top-left corner (not included in F3/F7 captures or F6 recordings).");

  rows::section("Reset");
  if (rows::action("Reset Overlay settings", "", "Restores Overlay options to their defaults.")) {
    seti("overlay_metrics", 0); seti("overlay_fps", 1); seti("overlay_low", 1);
    seti("overlay_speed", 0); seti("overlay_graph", 1); seti("overlay_pos", 0); seti("show_fps", 0);
    notify("Overlay settings reset.");
  }
  rows::end();
}

static void tab_system(void) {
  rows::begin("##system");
  rows::section("Appearance & game");
  {
    const char* tnames[8];
    for (int i = 0; i < kThemeCount && i < 8; i++) tnames[i] = kThemes[i].name;
    int t = g_theme_idx;
    if (rows::choice("Menu theme", &t, tnames, kThemeCount, 0,
                     "Changes the color palette of the Quick Settings menu, toasts, and performance overlay immediately.")) {
      g_theme_idx = t; seti("menu_theme", t);
    }
  }
  if (rows::ini_toggle("Skip opening movie", "skip_intro", 1,
                       "Plays a 1-second cut instead of the 3-minute opening movie. Applies on next launch."))
    notify(RESTART_NOTE);
  {
    static const char* const ln[] = {"English (US)", "English (UK)", "Portuguese (Brazil)", "Spanish (Latin America)", "Spanish (Spain)", "French", "German", "Italian", "Japanese"};
    static const char* const lv[] = {"1", "12", "17", "14", "5", "2", "3", "4", "0"};
    if (rows::ini_combo("Game language", "language", ln, lv, 9, "1",
                        "Selects the game's text and voice language. Applies on next launch."))
      notify(RESTART_NOTE);
  }
  {
    static const char* const mn[] = {"Automatic (3.2 GB)", "4 GB (console)", "6 GB (extended)", "8 GB (extended)"};
    static const char* const mv[] = {"0", "4", "6", "8"};
    if (rows::ini_combo("Guest memory limit", "memory_gb", mn, mv, 4, "0",
                        "Amount of RAM exposed to the recompiled game. Applies on next launch."))
      notify(RESTART_NOTE);
  }

  rows::section("Folders");
  if (rows::action("Open game folder", "", "Opens the folder containing the executable, .ini, and logs."))
    backend_open_folder(g_exedir);
  if (rows::action("Open saves folder", "", "Opens the user save data folder for backups or transfers.")) {
    char sp[1024]; snprintf(sp, sizeof sp, "%s/%s_data/save", g_exedir, g_exename);
    plat_mkdir(sp);
    backend_open_folder(sp);
  }

  rows::section("Diagnostics");
  {
    static const char* const lg[] = {"Normal", "Verbose (slower)"};
    static const char* const lv[] = {"1", "2"};
    rows::ini_combo("Log detail", "log", lg, lv, 2, "1", "Verbose logs extra diagnostics to the .log file at a small performance cost.");
  }
#ifdef _WIN32
  rows::ini_toggle("Write crash dumps", "crash_dump", 0,
                   "Writes a small crash_*.dmp file next to the log if the game crashes (contains call stacks only, no game memory).");
#endif

  rows::section("Session & reset");
  if (rows::action("Resume game", "", "Closes the Quick Settings menu and returns to the game."))
    set_open(0);

  static double arm_reset = -10.0;
  bool reset_armed = (g_clock_s - arm_reset) < 4.0;
  if (rows::action("Reset all settings", reset_armed ? "Press again to confirm" : "",
                   "Resets Video, Audio, Controls, Shortcuts, Overlay, and System settings to defaults. Select twice to confirm.",
                   reset_armed)) {
    if (reset_armed) {
      seti("docked", 1); ini_set_apply("aspect_ratio", "16:9"); seti("wide_hud", 1);
      ini_set_apply("resolution", "1"); seti("dynamic_resolution", 0); setf("dynamic_resolution_min", 0.6f);
      ini_set_apply("anisotropic_filtering", "0"); seti("shadows", 1); seti("texture_cache", 1);
      seti("shader_thread", 1); ini_set_apply("fps_limit", "60"); seti("forced_vsync", 0);
      seti("always_on_top", 0); ini_set_apply("lsfg", "1"); ini_set_apply("lsfg_target", "60");
      seti("volume", 100); seti("mute", 0); seti("audio_slowdown", 1);
      seti("pad_buttons", 0); seti("multi_controller", 1); hid_set_single(0); seti("single_joycon", 0);
      keybind_reset(); padbind_reset(); hotkey_reset(); g_capture = -1;
      seti("overlay_metrics", 0); seti("overlay_fps", 1); seti("overlay_low", 1);
      seti("overlay_speed", 0); seti("overlay_graph", 1); seti("overlay_pos", 0); seti("show_fps", 0);
      g_theme_idx = 0; seti("menu_theme", 0); seti("skip_intro", 1); seti("memory_gb", 0); seti("log", 1);
      arm_reset = -10.0;
      notify("All settings restored to defaults.");
    } else {
      arm_reset = g_clock_s;
    }
  }

  static double arm_quit = -10.0;
  bool quit_armed = (g_clock_s - arm_quit) < 4.0;
  if (rows::action("Quit game", quit_armed ? "Press again to quit" : "",
                   "Closes OpenJamboree. Any progress since the last save will be lost. Select twice to confirm.",
                   quit_armed, th().bad)) {
    if (quit_armed) backend_request_quit();
    else arm_quit = g_clock_s;
  }

  rows::page_note("OpenJamboree-Continued (Super Mario Party Jamboree PC Port)\n"
                  "Built on SwitchRecomp by MZ Labs (AGPL v3). Menu inspired by SuperstarsRecomp & SavageWindRecomp (MIT).");
  rows::end();
}

static const char* const TABS[] = {"Video", "Audio", "Controls", "Online", "Overlay", "System"};
static void (*const TAB_FN[])(void) = {tab_video, tab_audio, tab_controls, tab_online, tab_overlay, tab_system};
enum { NTABS = 6, T_CONTROLS = 2 };

/* ---------------------------------------------------------------- header widgets (theme pill & close X) */
static bool draw_theme_pill(float x, float y, float h) {
  float k = g_k, fs = g_fs_body * 0.84f, dot_r = 5.5f * k, px = 14.0f * k, gap = 8.0f * k;
  ImVec2 ts = g_font->CalcTextSizeA(fs, FLT_MAX, 0, th().name);
  float w = px * 2.0f + dot_r * 2.0f + gap + ts.x;
  ImGui::SetCursorScreenPos(ImVec2(x - w, y));
  bool clicked = ImGui::InvisibleButton("##theme_pill", ImVec2(w, h));
  float t = eased(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 22.0f);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p(x - w, y), q(x, y + h);
  float r = h * 0.5f;
  dl->AddRectFilled(p, q, fade(mix(IM_COL32(255, 255, 255, 14), IM_COL32(255, 255, 255, 30), t)), r);
  dl->AddRect(p, q, fade(mix(IM_COL32(255, 255, 255, 34), th().accent, t)), r, 0, std::max(1.0f, 1.2f * k));
  dl->AddCircleFilled(ImVec2(p.x + px + dot_r, p.y + h * 0.5f), dot_r, fade(th().accent));
  dl->AddText(g_font, fs, ImVec2(p.x + px + dot_r * 2.0f + gap, p.y + (h - ts.y) * 0.5f),
              fade(mix(th().text_dim, th().text, t)), th().name);
  if (clicked) {
    g_theme_idx = (g_theme_idx + 1) % kThemeCount;
    seti("menu_theme", g_theme_idx);
    return true;
  }
  return false;
}

static bool draw_close_x(float x, float y, float sz) {
  ImGui::SetCursorScreenPos(ImVec2(x - sz, y));
  bool clicked = ImGui::InvisibleButton("##close_x", ImVec2(sz, sz));
  float t = eased(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 22.0f);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p(x - sz, y), q(x, y + sz);
  ImU32 col = fade(mix(th().text_dim, th().accent, t));
  float m = sz * 0.30f, w = (2.2f + 0.6f * t) * g_k;
  dl->AddRectFilled(p, q, fade(IM_COL32(255, 255, 255, 22), t), 8.0f * g_k);
  dl->AddLine(ImVec2(p.x + m, p.y + m), ImVec2(q.x - m, q.y - m), col, w);
  dl->AddLine(ImVec2(q.x - m, p.y + m), ImVec2(p.x + m, q.y - m), col, w);
  return clicked;
}

/* ---------------------------------------------------------------- automated visual test capture */
static char g_test_tab[32]; static int g_test_frames = -1;
static void test_shot(int w, int h) {
  if (g_test_frames < 0 || ++g_test_frames != 60) return;
  unsigned char* px = (unsigned char*)malloc((size_t)w * h * 3); if (!px) return;
  glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);
  char p[96]; plat_mkdir("captures"); snprintf(p, sizeof p, "captures/menu_%s.ppm", g_test_tab);
  FILE* f = fopen(p, "wb");
  if (f) { fprintf(f, "P6\n%d %d\n255\n", w, h); for (int y = h - 1; y >= 0; y--) fwrite(px + (size_t)y * w * 3, 1, (size_t)w * 3, f); fclose(f); }
  free(px);
}

/* ---------------------------------------------------------------- frame */
extern "C" void menu_draw_gl(void) {
  if (g_test_frames < 0 && !g_test_tab[0]) {
    const char* e = getenv("SWR_MENU_TEST");
    snprintf(g_test_tab, sizeof g_test_tab, "%s", e && *e ? e : "-");
    if (e && *e) {
      g_test_frames = 0; set_open(1);
      const char* k = getenv("SWR_MENU_PAD"); if (k && *k) { g_test_pad = atoi(k); g_pad_hints = true; }
      const char* tm = getenv("SWR_MENU_THEME"); if (tm && *tm) g_theme_idx = std::clamp(atoi(tm), 0, kThemeCount - 1);
      char* c = strchr(g_test_tab, ':'); if (c) { g_sel = atoi(c + 1); *c = 0; }
      /* match current tabs and legacy tab names */
      if (!strcmp(g_test_tab, "graphics")) g_tab = 0;
      else if (!strcmp(g_test_tab, "network")) g_tab = 3;
      else if (!strcmp(g_test_tab, "game") || !strcmp(g_test_tab, "about")) g_tab = 5;
      else for (int i = 0; i < NTABS; i++) {
        char t[16]; snprintf(t, sizeof t, "%s", TABS[i]);
        for (char* q = t; *q; q++) *q = (char)(*q | 0x20);
        if (!strcmp(t, g_test_tab)) g_tab = i;
      }
    }
  }

  static std::chrono::steady_clock::time_point last;
  static bool have_last;
  auto now = std::chrono::steady_clock::now();
  float raw_dt = have_last ? std::chrono::duration<float>(now - last).count() : (1.0f / 60.0f);
  last = now; have_last = true;
  if (raw_dt > 0.0f) { g_clock_s += raw_dt; record_frame_ms(raw_dt * 1000.0f); }

  static float g_reveal = 0.0f;
  bool want_metrics = iv("overlay_metrics", 0) != 0;
  bool want_notices = notices_active();
  bool open_now = g_open != 0;
  if (!open_now && g_reveal <= 0.002f && !want_metrics && !want_notices) {
    if (g_ready) {
      drain();
      g_capture = -1; g_pad_now = 0;
      if (GImGui->ActiveId) ImGui::ClearActiveID();
    }
    return;
  }

  int w, h; backend_window_size(&w, &h);
  if (w < 1 || h < 1) return;
  if (!g_ready) setup(h);
  if (g_test_frames < 0) g_theme_idx = std::clamp(iv("menu_theme", g_theme_idx), 0, kThemeCount - 1);
  apply_style((float)h);

  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2((float)w, (float)h);
  io.DeltaTime = std::clamp(raw_dt, 1.0f / 240.0f, 0.25f);

  drain();
  if (!open_now) {
    g_capture = -1; g_pad_now = 0;
    if (GImGui->ActiveId) ImGui::ClearActiveID();
    if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);
  }

  static bool was_open = false;
  bool appearing = open_now && !was_open;
  was_open = open_now;
  g_reveal = approach(g_reveal, open_now ? 1.0f : 0.0f, open_now ? 18.0f : 22.0f);
  if (g_test_frames >= 0 && open_now) g_reveal = 1.0f;

  bool end_typing = false;
  if (open_now) {
    pad_repeat(io.DeltaTime);
    static int was_cap = -1;
    if (g_capture != was_cap) { was_cap = g_capture; g_capture_left = 6.0f; }
    else if (g_capture >= 0 && (g_capture_left -= io.DeltaTime) <= 0.0f) g_capture = -1;

    if (io.WantTextInput) { end_typing = g_nav.back || g_nav.accept; g_nav = Nav(); }
    if (g_nav.back) {
      if (g_capture >= 0) g_capture = -1;
      else { set_open(0); g_nav = Nav(); }
    }
    if (g_capture >= 0) { bool b = g_nav.back; g_nav = Nav(); g_nav.back = b; }
    if (g_nav.prev_tab || g_nav.next_tab) {
      g_tab = (g_tab + (g_nav.next_tab ? 1 : NTABS - 1)) % NTABS;
      g_sel = 0; g_moved = true; g_capture = -1;
    } else {
      g_moved = (g_test_frames >= 0 && g_test_frames < 3);
    }
    if (g_nrows > 0 && (g_nav.up || g_nav.down)) {
      g_sel = (g_sel + (g_nav.down ? 1 : g_nrows - 1)) % g_nrows;
      g_moved = true;
    }
  }

  ImGui_ImplOpenGL3_NewFrame();
  ImGui::NewFrame();
  if (end_typing) ImGui::ClearActiveID();

  if (want_metrics) draw_metrics();

  if (g_reveal > 0.002f) {
    const float k = g_k;
    const float vis = smoothstep(g_reveal);
    ImGui::PushFont(g_font, g_fs_body);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, vis);

    /* Subtle dark scrim behind the menu */
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(4, 7, 18, (int)(155 * vis)));

    /* Window rises smoothly into place (SuperstarsRecomp style) */
    float pw = std::min(io.DisplaySize.x * 0.90f, 1440.0f * k);
    float ph = std::min(io.DisplaySize.y - 52.0f * k, 860.0f * k);
    float rise = (1.0f - vis) * 20.0f * k;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f + rise), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##oj_quick_settings", NULL, wf)) {
      ImDrawList* wdl = ImGui::GetWindowDrawList();
      ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
      if (th().rim_glow) {
        float rad = ImGui::GetStyle().WindowRounding;
        wdl->AddRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                     fade(mix(IM_COL32(140, 185, 255, 85), th().accent, 0.35f)), rad, 0, std::max(1.2f, 1.5f * k));
        wdl->AddLine(ImVec2(wp.x + rad, wp.y + 1.0f * k), ImVec2(wp.x + ws.x - rad, wp.y + 1.0f * k),
                     fade(th().accent, 0.48f), std::max(1.0f, 1.4f * k));
      }

      /* Header: Quick Settings title + top-right Theme pill & Close X */
      float hdr_y = ImGui::GetCursorScreenPos().y;
      ImGui::PushFont(g_title, g_fs_title);
      ImGui::TextColored(col4(th().text), "Quick Settings");
      ImGui::PopFont();
      float right_edge = wp.x + ws.x - ImGui::GetStyle().WindowPadding.x;
      float close_sz = 40.0f * k;
      float pill_h = 36.0f * k;
      if (draw_close_x(right_edge, hdr_y + 2.0f * k, close_sz)) set_open(0);
      draw_theme_pill(right_edge - close_sz - 12.0f * k, hdr_y + (close_sz - pill_h) * 0.5f + 2.0f * k, pill_h);

      ImGui::SetCursorScreenPos(ImVec2(wp.x + ImGui::GetStyle().WindowPadding.x, hdr_y + g_fs_title + 10.0f * k));

      /* Tab bar with gliding accent underline */
      static float line_x0 = -1.0f, line_x1 = -1.0f;
      static int shown_tab = -1;
      static float page_a = 1.0f, page_dir = 0.0f;
      float tab_h = g_fs_body * 1.75f;
      ImVec2 tab_start = ImGui::GetCursorScreenPos();
      float tx = tab_start.x, ty = tab_start.y;
      float cur_x0 = tx, cur_x1 = tx + 60.0f;
      for (int i = 0; i < NTABS; i++) {
        ImVec2 ts = g_bold->CalcTextSizeA(g_fs_body, FLT_MAX, 0, TABS[i]);
        float tw = ts.x + 34.0f * k;
        ImGui::SetCursorScreenPos(ImVec2(tx, ty));
        ImGui::PushID(500 + i);
        if (ImGui::InvisibleButton("##tab", ImVec2(tw, tab_h))) {
          if (g_tab != i) { g_tab = i; g_sel = 0; g_moved = true; g_capture = -1; }
        }
        bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        if (i == g_tab) {
          wdl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tw, ty + tab_h), fade(IM_COL32(255, 255, 255, 14)), 8.0f * k);
          cur_x0 = tx + 6.0f * k; cur_x1 = tx + tw - 6.0f * k;
        } else if (hov) {
          wdl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tw, ty + tab_h), fade(IM_COL32(255, 255, 255, 10)), 8.0f * k);
        }
        ImU32 tcol = (i == g_tab) ? th().text : hov ? th().text : th().text_dim;
        wdl->AddText(i == g_tab ? g_bold : g_font, g_fs_body, ImVec2(tx + 17.0f * k, ty + (tab_h - ts.y) * 0.5f), fade(tcol), TABS[i]);
        tx += tw + 6.0f * k;
      }
      float cw = ws.x - ImGui::GetStyle().WindowPadding.x * 2.0f;
      wdl->AddLine(ImVec2(tab_start.x, ty + tab_h), ImVec2(tab_start.x + cw, ty + tab_h), fade(IM_COL32(255, 255, 255, 22)), std::max(1.0f, k));
      if (line_x0 < 0.0f || appearing || g_test_frames >= 0) { line_x0 = cur_x0; line_x1 = cur_x1; }
      line_x0 = approach(line_x0, cur_x0, 18.0f);
      line_x1 = approach(line_x1, cur_x1, 18.0f);
      float ul_h = 3.5f * k;
      wdl->AddRectFilled(ImVec2(line_x0, ty + tab_h - ul_h), ImVec2(line_x1, ty + tab_h), fade(th().accent), ul_h);

      /* Sliding + fading page body */
      if (shown_tab != g_tab) {
        page_dir = shown_tab < 0 ? 0.0f : (g_tab > shown_tab ? 1.0f : -1.0f);
        page_a = (shown_tab < 0 || g_test_frames >= 0) ? 1.0f : 0.0f;
        shown_tab = g_tab;
      }
      page_a = approach(page_a, 1.0f, 14.0f);

      float footer_h = 54.0f * k;
      ImGui::SetCursorScreenPos(ImVec2(tab_start.x + (1.0f - smoothstep(page_a)) * 32.0f * k * page_dir, ty + tab_h + 14.0f * k));
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, vis * (0.15f + 0.85f * smoothstep(page_a)));
      g_row = 0;
      char pid[16]; snprintf(pid, sizeof pid, "##page%d", g_tab);
      ImGui::BeginChild(pid, ImVec2(cw, -footer_h), ImGuiChildFlags_None);
      TAB_FN[g_tab]();
      ImGui::EndChild();
      ImGui::PopStyleVar();
      g_nrows = g_row;
      if (g_sel >= g_nrows) g_sel = g_nrows > 0 ? g_nrows - 1 : 0;
      if (g_tab != T_CONTROLS) g_capture = -1;

      /* Footer bar with centered pill badges */
      float fy = wp.y + ws.y - footer_h * 0.5f - 2.0f * k;
      wdl->AddLine(ImVec2(wp.x + 28.0f * k, wp.y + ws.y - footer_h),
                   ImVec2(wp.x + ws.x - 28.0f * k, wp.y + ws.y - footer_h), fade(IM_COL32(255, 255, 255, 24)), std::max(1.0f, k));
      const char* mkey = hotkey_name(hotkey_vk(0));
      if (!mkey) mkey = "F1";
      if (g_pad_hints) {
        int pk = pad_kind();
        FooterHint list[] = {
          {pad_label(0, pk), "Select"}, {pad_label(1, pk), "Back"},
          {pad_label(4, pk), ""}, {pad_label(5, pk), "Tab"},
          {"View+Menu", "Close"},
        };
        draw_footer_hints(wdl, wp.x + ws.x * 0.5f, fy, 26.0f * k, list, 5);
      } else {
        FooterHint list[] = {
          {"Enter", "Select"}, {"Arrows", "Move / Change"}, {"Q", ""}, {"E", "Tab"}, {mkey, "Close"},
        };
        draw_footer_hints(wdl, wp.x + ws.x * 0.5f, fy, 26.0f * k, list, 5);
      }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopFont();
  }

  if (want_notices) draw_notices();

  ImGui::Render();
  typedef void (APIENTRY *BindFB)(unsigned, unsigned);
  static BindFB bind = (BindFB)backend_gl_proc("glBindFramebuffer");
  if (bind) bind(0x8D40 /* GL_FRAMEBUFFER */, 0);
  glViewport(0, 0, w, h);
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
  test_shot(w, h);
}
