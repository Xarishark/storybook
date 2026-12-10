#include "app.h"
#include "game_host.h"
#include "platform.h"
#include "ui_render.h"
#include "update.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>
#include <sys/stat.h>

namespace {

// the layout size of every screen, in dp; the window scales it (rescale)
constexpr float LAYOUT_W = 1280, LAYOUT_H = 800;

// the build's steps as five picture-book rows, and how much of the whole build each step is (about)
struct Group { const char *num, *name, *note; std::vector<std::string> steps; };
const std::vector<Group>& groups()
{
	static const std::vector<Group> g = {
		{"1", "Read the dump", "Tools, version and game files", {"deps", "verify"}},
		{"2", "Unpack and mods", "Code files and your code mods", {"convert", "mods"}},
		{"3", "Lift the code", "Switch code to portable C", {"tables", "lift"}},
		{"4", "Compile", "The longest step", {"compile"}},
		{"5", "Link and finish", "The game library and runtime", {"link", "check"}},
	};
	return g;
}
float weight(const std::string& step)
{
	static const std::vector<std::pair<std::string, float>> w = {{"deps", 1}, {"verify", 4}, {"convert", 2}, {"mods", 1}, {"tables", 3},
		{"lift", 14}, {"compile", 62}, {"link", 11}, {"check", 2}};
	for (auto& [s, v] : w)
		if (s == step)
			return v / 100.f;
	return 0;
}
int step_index(const std::string& step)
{
	const auto& s = BuildRunner::steps();
	auto it = std::find(s.begin(), s.end(), step);
	return it == s.end() ? -1 : int(it - s.begin());
}
const char* phase_of(const std::string& step)
{
	static const std::vector<std::pair<std::string, const char*>> p = {{"deps", "checking tools"}, {"verify", "checking your dump"},
		{"convert", "unpacking"}, {"mods", "applying mods"}, {"tables", "reading the SDK"}, {"lift", "lifting code"},
		{"compile", "compiling"}, {"link", "linking"}, {"check", "finishing"}};
	for (auto& [s, v] : p)
		if (s == step)
			return v;
	return "working";
}
std::string upper_str(std::string s)
{
	for (char& ch : s)
		ch = char(std::toupper(static_cast<unsigned char>(ch)));
	return s;
}
std::string lower_ext(const std::string& path)
{
	const size_t dot = path.rfind('.');
	if (dot == std::string::npos)
		return "";
	std::string ext = path.substr(dot);
	for (char& ch : ext)
		ch = char(std::tolower(static_cast<unsigned char>(ch)));
	return ext;
}
// a game file rather than a folder: a .nup (no keys), or an .xci / .nsp (the console's keys)
bool has_pkg_ext(const std::string& path)
{
	const std::string ext = lower_ext(path);
	return ext == ".nup" || ext == ".xci" || ext == ".nsp";
}

struct SettingDef {
	const char *key, *name, *note;
	std::vector<std::pair<const char*, const char*>> options;
	int tab = 0;
	const char *dflt = nullptr;
	const char *file = "/graphics.ini", *section = "";
};
#if defined(_WIN32)
#define UPSCALER_NOTE "DLSS, FSR 4 and XeSS need their files (below)"
#elif defined(__linux__) && defined(__x86_64__)
#define UPSCALER_NOTE "DLSS: file below; FSR 4 and XeSS: Windows"
#else
#define UPSCALER_NOTE "DLSS: Windows/Linux PCs; FSR 4, XeSS: Windows"
#endif
const std::vector<SettingDef>& setting_defs()
{
	static const std::vector<SettingDef> d = {
		{"window", "Display mode", "Windowed, borderless, or fullscreen", {{"windowed", "Windowed"}, {"borderless", "Borderless"}, {"fullscreen", "Fullscreen"}}, 0},
		{"size", "Window size", "The window in windowed mode",
			{{"1280x720", "1280 × 720"}, {"1600x900", "1600 × 900"}, {"1920x1080", "1920 × 1080"}, {"2560x1440", "2560 × 1440"}, {"3840x2160", "3840 × 2160"}}, 0},
		{"vsync", "Vertical sync", "Auto locks to a multiple of the target rate",
			{{"auto", "Auto"}, {"display", "Display"}, {"clock", "Clock"}, {"off", "Off"}, {"on", "On"}, {"mailbox", "Mailbox"}}, 0},
		{"frame_rate", "Frame rate", "60 to 960 fps (any integer in graphics.ini); next start",
			{{"60", "60 fps"}, {"90", "90 fps"}, {"120", "120 fps"}, {"144", "144 fps"}, {"165", "165 fps"}, {"180", "180 fps"},
			 {"240", "240 fps"}, {"360", "360 fps"}, {"480", "480 fps"}, {"720", "720 fps"}, {"960", "960 fps"}}, 0},
		{"cutscene_fps", "Cutscene frame rate", "30 or 60 fps at 60 fps; matches target above 60",
			{{"30", "30 fps"}, {"60", "60 fps"}}, 0},
		{"frame_time_overlay", "Performance overlay", "Frame rate and frame time at the top right of the picture", {{"off", "Off"}, {"on", "On"}}, 0},
		{"audio_output", "Audio output", "Surround sends the game's 5.1 mix to your speakers; next start", {{"stereo", "Stereo"}, {"surround", "Surround (5.1)"}}, 0, "stereo"},
		{"volume", "Volume", "100 % is the game's own level; above it loud passages can distort",
			{{"0", "Muted"}, {"25", "25 %"}, {"50", "50 %"}, {"75", "75 %"}, {"100", "100 %"}, {"125", "125 %"}, {"150", "150 %"}, {"175", "175 %"}, {"200", "200 %"}}, 0, "100"},
		// the launcher's own (config/launcher.ini; the game never reads it): App::sound
		{"sounds", "Launcher sounds", "Soft ticks as you move through these pages", {{"on", "On"}, {"off", "Off"}}, 0, nullptr, "/launcher.ini"},
		{"resolution_scale", "Internal resolution", "The picture's height; 900p is its own, 2160p is 4K",
			{{"0.4", "360p"}, {"0.5", "450p"}, {"0.6", "540p"}, {"0.75", "675p"}, {"0.8", "720p"}, {"1.0", "900p"}, {"1.2", "1080p"}, {"1.6", "1440p"}, {"2.0", "1800p"}, {"2.4", "2160p"}, {"3.0", "2700p"}},
			1, "1.0"},
		{"hdr", "HDR", "Auto follows the desktop's HDR; highlights go above white", {{"auto", "Auto"}, {"off", "Off"}, {"on", "On"}}, 1},
		{"hdr_format", "HDR format", "HDR10 (10-bit PQ) or scRGB (16-bit linear float)", {{"hdr10", "HDR10"}, {"scrgb", "scRGB"}}, 1},
		{"hdr_paper_white", "HDR white", "The game's white with HDR on; Auto is the desktop's",
			{{"auto", "Auto"}, {"100", "100 nits"}, {"150", "150 nits"}, {"200", "200 nits"}, {"250", "250 nits"}, {"300", "300 nits"}, {"400", "400 nits"}}, 1},
		{"hdr_peak", "HDR peak", "Your monitor's peak brightness, for bright highlights",
			{{"auto", "Auto"}, {"400", "400 nits"}, {"600", "600 nits"}, {"800", "800 nits"}, {"1000", "1000 nits"}, {"1500", "1500 nits"}, {"2000", "2000 nits"}, {"4000", "4000 nits"}}, 1},
		{"hdr_gamma", "HDR gamma", "Gamma 2.2 (deep blacks) or sRGB (lighter darks)", {{"2.2", "Gamma 2.2"}, {"srgb", "sRGB"}}, 1},
		{"aspect", "Picture fit", "Keep the picture's shape, or fill the window", {{"keep", "Keep shape"}, {"stretch", "Stretch"}}, 1},
		{"aspect_ratio", "Aspect ratio", "Game picture shape; Auto follows the monitor",
			{{"16:9", "16:9"}, {"auto", "Auto"}}, 1},
		{"hud_area", "HUD area", "Anchor corner HUD to screen edges or keep within 16:9",
			{{"screen", "Screen"}, {"16:9", "16:9"}}, 1},
		{"upscaler", "Upscaling", UPSCALER_NOTE,
			{{"off", "Off"}, {"fsr3", "FSR 3 Native AA"}, {"fsr3_quality", "FSR 3 Quality"}, {"fsr3_balanced", "FSR 3 Balanced"}, {"fsr3_performance", "FSR 3 Performance"}, {"fsr3_ultra_performance", "FSR 3 Ultra Performance"},
			 {"dlaa", "DLAA"}, {"dlss_quality", "DLSS Quality"}, {"dlss_balanced", "DLSS Balanced"}, {"dlss_performance", "DLSS Performance"}, {"dlss_ultra_performance", "DLSS Ultra Performance"},
			 {"fsr4", "FSR 4 Native AA"}, {"fsr4_quality", "FSR 4 Quality"}, {"fsr4_balanced", "FSR 4 Balanced"}, {"fsr4_performance", "FSR 4 Performance"}, {"fsr4_ultra_performance", "FSR 4 Ultra Performance"},
			 {"xess", "XeSS Native AA"}, {"xess_quality", "XeSS Quality"}, {"xess_balanced", "XeSS Balanced"}, {"xess_performance", "XeSS Performance"}, {"xess_ultra_performance", "XeSS Ultra Performance"}}, 2},
		{"button_prompts", "Button prompts", "Auto follows what you use",
			{{"auto", "Auto"}, {"playstation", "PlayStation"}, {"xbox", "Xbox"}, {"switch", "Switch"}, {"keyboard", "Keyboard"}}, 3, nullptr, "/controllers.ini", "general"},
		{"layout", "Face buttons", "Which button confirms: the right one or the one marked A",
			{{"auto", "Auto"}, {"positional", "Nintendo"}, {"labels", "Xbox / PlayStation"}}, 3, nullptr, "/controllers.ini", "general"},
		{"deadzone", "Stick dead zone", "Raise it if a stick drifts on its own",
			{{"0.00", "0 %"}, {"0.05", "5 %"}, {"0.10", "10 %"}, {"0.15", "15 %"}, {"0.20", "20 %"},
			 {"0.25", "25 %"}, {"0.30", "30 %"}, {"0.35", "35 %"}, {"0.40", "40 %"}, {"0.45", "45 %"}, {"0.50", "50 %"}},
			3, "0.10", "/controllers.ini", "general"},
		{"input", "Input devices", "Pads, keyboard + mouse, or both together",
			{{"both", "Both"}, {"keyboard", "Keyboard only"}, {"controller", "Controller only"}}, 3, nullptr, "/controllers.ini", "general"},
		{"mouse_camera", "Mouse right stick", "Steer Cheshire with the mouse in addition to keys",
			{{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "keyboard"},
		{"mouse_invert_y", "Mouse invert Y", "Flip vertical mouse right-stick direction",
			{{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "keyboard"},
	};
	return d;
}
const char* default_value(const SettingDef& d) { return d.dflt ? d.dflt : d.options.front().first; }
bool same_value(const std::string& a, const std::string& b)
{
	char *ea = nullptr, *eb = nullptr;
	double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
	if (ea != a.c_str() && !*ea && eb != b.c_str() && !*eb)
		return std::fabs(x - y) < 1e-6;
	return SDL_strcasecmp(a.c_str(), b.c_str()) == 0;
}
int option_index(const SettingDef& d, const std::string& value)
{
	for (size_t i = 0; i < d.options.size(); i++)
		if (same_value(d.options[i].first, value))
			return int(i);
	return -1;
}
bool numbers(const char* s, double& a, double& b)
{
	char* e = nullptr;
	a = std::strtod(s, &e);
	b = e != s && *e ? std::strtod(e + 1, nullptr) : 0;
	return e != s;
}
bool before(double a0, double a1, double b0, double b1) { return a0 < b0 || (a0 == b0 && a1 < b1); }
int next_option(const SettingDef& d, const std::string& value, int dir)
{
	const int n = int(d.options.size());
	if (const int i = option_index(d, value); i >= 0)
		return (i + dir + n) % n;
	double v0, v1, o0, o1, b0 = 0, b1 = 0;
	int best = -1;
	for (int k = 0, num = numbers(value.c_str(), v0, v1); k < n && num; k++)
		if (numbers(d.options[size_t(k)].first, o0, o1) && (dir > 0 ? before(v0, v1, o0, o1) : before(o0, o1, v0, v1)) &&
			(best < 0 || (dir > 0 ? before(o0, o1, b0, b1) : before(b0, b1, o0, o1))))
			best = k, b0 = o0, b1 = o1;
	return best >= 0 ? best : dir > 0 ? 0 : n - 1;
}
std::string read_setting(const std::string& config, const SettingDef& d)
{
	const std::string ini = config + d.file;
	if (!std::strcmp(d.key, "size"))
		return ini_get(ini, "", "width", "1280") + "x" + ini_get(ini, "", "height", "720");
	return ini_get(ini, d.section, d.key, default_value(d));
}
// borderless and fullscreen take the monitor's size, so the window size row is greyed out (pcmenu.c's lock 3)
bool setting_off(const std::string& config, const SettingDef& d)
{
	return !std::strcmp(d.key, "size") && ini_get(config + d.file, "", "window", "windowed") != "windowed";
}
void write_setting(const std::string& config, const SettingDef& d, const std::string& value)
{
	const std::string ini = config + d.file;
	if (const size_t x = value.find('x'); !std::strcmp(d.key, "size") && x != std::string::npos)
	{
		ini_set(ini, "", "width", value.substr(0, x));
		ini_set(ini, "", "height", value.substr(x + 1));
	}
	else
		ini_set(ini, d.section, d.key, value);
}

std::string minutes(double s)
{
	char b[32];
	std::snprintf(b, sizeof b, s < 60 ? "%.0f s" : "%.0f min", s < 60 ? s : s / 60);
	return b;
}

const bool TEXTURES = false;
const double TEX_NEED = 19.5e9;
double folder_bytes(const std::string& dir)
{
	std::error_code ec;
	double used = 0;
	for (const auto& e : std::filesystem::directory_iterator(dir, ec))
		if (e.is_regular_file(ec))
			used += double(e.file_size(ec));
	return used;
}

const char* start_error(const std::string& repo)
{
	return build_command(repo, "setup").empty() ? NO_BUILD_TOOL : "The build tool cannot be started.";
}

// The vendors' upscaler files: sbbuild runtimes downloads them, once the player pressed Get DLSS / Get FSR 4 / Get XeSS under the
// licence the Upscaling tab names, in the background; one download at a time. gen counts its changes for tick().
struct VendorFetch {
	std::mutex m;
	bool busy = false;
	int gen = 0;
	std::string said;      // the last download's last line: what it did, or why not
};
VendorFetch& vendor_fetch()
{
	static VendorFetch* v = new VendorFetch;   // never freed: a download still running at exit finds it
	return *v;
}
#if defined(_WIN32) || (defined(__linux__) && defined(__x86_64__))
// the file the game looks for beside storybook-launcher(.exe), in its pinned version or the player's own (runtime/nvn_vk_dlss.c)
bool has_dlss(const std::string& root)
{
#ifdef _WIN32
	return file_exists(root + "/nvngx_dlss.dll");
#else
	std::error_code ec;
	for (const auto& e : std::filesystem::directory_iterator(root, ec))
		if (e.path().filename().string().rfind("libnvidia-ngx-dlss.so", 0) == 0)
			return true;
	return false;
#endif
}
#endif

void write_bmp_rgba(const char* path, const uint8_t* rgba, int w, int h, bool bgra)
{
	FILE* f = std::fopen(path, "wb");
	if (!f)
		return;
	const uint32_t row = (uint32_t(w) * 3 + 3) & ~3u;
	const uint32_t size = 54 + row * uint32_t(h);
	uint8_t hd[54] = {'B', 'M'};
	std::memcpy(hd + 2, &size, 4);
	uint32_t off = 54, bih = 40;
	std::memcpy(hd + 10, &off, 4);
	std::memcpy(hd + 14, &bih, 4);
	std::memcpy(hd + 18, &w, 4);
	std::memcpy(hd + 22, &h, 4);
	hd[26] = 1;
	hd[28] = 24;
	std::fwrite(hd, 1, 54, f);
	std::vector<uint8_t> line(row, 0);
	for (int y = h - 1; y >= 0; y--)
	{
		const uint8_t* s = rgba + size_t(y) * size_t(w) * 4;
		for (int x = 0; x < w; x++)
		{
			line[size_t(x) * 3 + 0] = bgra ? s[x * 4 + 0] : s[x * 4 + 2];
			line[size_t(x) * 3 + 1] = s[x * 4 + 1];
			line[size_t(x) * 3 + 2] = bgra ? s[x * 4 + 2] : s[x * 4 + 0];
		}
		std::fwrite(line.data(), 1, row, f);
	}
	std::fclose(f);
}

} // namespace

// ---------------------------------------------------------------------------------------------------- start and loop
App::~App()
{
	release_window();
	if (window)
	{
		SDL_DestroyWindow(window);
		window = nullptr;
	}
	close_log();
}

// written fresh at every start: the Windows launcher has no console, so a start that stops leaves its reason here
void App::open_log()
{
	std::error_code ec;
	std::filesystem::create_directories(paths.logs, ec);
	log_path = paths.logs + "/launcher.log";
	log_file = std::fopen(log_path.c_str(), "wb");
	const int v = SDL_GetVersion();
	log_line("launcher: %s (SDL %d.%d.%d)", SB_VERSION, SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
	log_line("launcher: repo=%s data=%s", paths.repo.c_str(), paths.data.c_str());
}

void App::close_log()
{
	if (system)
		system->log_file = nullptr;
	if (log_file)
	{
		std::fclose(log_file);
		log_file = nullptr;
	}
}

void App::log_line(const char* fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (log_file)
	{
		std::fprintf(log_file, "%s\n", buf);
		std::fflush(log_file);
	}
}

// a start that cannot go on: stderr, the log, and on Windows a message box naming the log (LAUNCHER_NO_DIALOG: none)
void App::fail(const std::string& message)
{
	std::fprintf(stderr, "launcher: %s\n", message.c_str());
	log_line("launcher: ERROR: %s", message.c_str());
	release_window();
	if (window)
	{
		SDL_DestroyWindow(window);
		window = nullptr;
	}
	close_log();
#ifdef _WIN32
	if (!std::getenv("LAUNCHER_NO_DIALOG"))
	{
		std::string body = message;
		if (!log_path.empty())
			body += "\n\nLog: " + log_path;
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, body.c_str(), nullptr);
	}
#endif
}

bool App::init(int argc, char** argv)
{
	paths = Paths::find(argc, argv);
	open_log();
	for (int i = 1; i < argc; i++)
		if (!std::strcmp(argv[i], "--returned") && i + 1 < argc)
			returned_code = std::atoi(argv[i + 1]);
		else if (!std::strcmp(argv[i], "--play"))
			want_play = play_only = true;
	if (returned_code == PROGRAM_SWITCH_EXIT)
	{
		const int p = program_switch_target(paths);
		if (p >= 0)
			program = p, after_switch = want_play = true;
	}
	SDL_SetAppMetadata(APP_NAME, nullptr, APP_ID);
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS))
	{
		fail(std::string("SDL cannot start: ") + SDL_GetError());
		return false;
	}
	const char* vdrv = SDL_GetCurrentVideoDriver();
	log_line("launcher: video driver=%s", vdrv ? vdrv : "(none)");
	if (!create_window() || !create_ui())
	{
		SDL_Quit();
		return false;
	}
	SetupState st = SetupState::read(paths.build);
	dump = st.dump;
	keys_path = st.keys;
	update_dump_kind();
	model.DirtyVariable("dump");
	model.DirtyVariable("keys_path");
	refresh_title();
	refresh_build();
	update::check(paths);
	if (const char* t = std::getenv("LAUNCHER_TAB"))
	{
		tab = std::atoi(t) % 4;
		model.DirtyVariable("tab");
	}
	if (const char* s = std::getenv("LAUNCHER_SCREEN"))
		go_now(s);
	SDL_ShowWindow(window);
	rescale();
	return true;
}

bool App::create_window()
{
	SDL_Rect usable{0, 0, 1920, 1080};
	SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
	float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
	scale = scale > 0 ? scale : 1;
	int w = int(LAYOUT_W * scale), h = int(LAYOUT_H * scale);
	if (w > usable.w * 0.9f || h > usable.h * 0.9f)
	{
		float f = std::min(usable.w * 0.9f / w, usable.h * 0.9f / h);
		w = int(w * f);
		h = int(h * f);
	}
	if (std::getenv("LAUNCHER_SHOT"))
		w = int(LAYOUT_W), h = int(LAYOUT_H);
#ifdef __APPLE__
	const SDL_WindowFlags api = SDL_WINDOW_METAL;
	const SDL_GPUShaderFormat shaders = SDL_GPU_SHADERFORMAT_MSL;
	const char* api_name = "Metal";
#else
	const SDL_WindowFlags api = SDL_WINDOW_VULKAN;
	const SDL_GPUShaderFormat shaders = SDL_GPU_SHADERFORMAT_SPIRV;
	const char* api_name = "Vulkan";
#endif
	// hidden until the GPU device and the screens are ready: a start that stops never flashes an empty window
	window = SDL_CreateWindow(APP_NAME, w, h, api | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
	if (!window)
	{
		fail(std::string("no window: ") + SDL_GetError());
		return false;
	}
	SDL_SetWindowMinimumSize(window, 640, 400);
	gpu = SDL_CreateGPUDevice(shaders, false, nullptr);
	if (!gpu)
	{
		fail(std::string("no ") + api_name + " device for the launcher's screens: " + SDL_GetError() +
			"\n\nMake sure your graphics driver is up to date and supports " + api_name + ".");
		return false;
	}
	const char* gdrv = SDL_GetGPUDeviceDriver(gpu);
	log_line("launcher: GPU driver=%s", gdrv ? gdrv : "(none)");
	if (!SDL_ClaimWindowForGPUDevice(gpu, window))
	{
		fail(std::string("cannot attach the launcher window to ") + api_name + ": " + SDL_GetError() +
			"\n\nMake sure your graphics driver is up to date and supports " + api_name + ".");
		return false;
	}
	gpu_claimed = true;
	// SDL keeps the mailbox mode for the swapchain it makes again when the hidden window is shown or resized
	const bool mailbox = SDL_WindowSupportsGPUPresentMode(gpu, window, SDL_GPU_PRESENTMODE_MAILBOX) &&
		SDL_SetGPUSwapchainParameters(gpu, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_MAILBOX);
	log_line("launcher: present mode=%s", mailbox ? "mailbox" : "vsync");
	return true;
}

bool App::create_ui()
{
	// the system interface first: the renderer's shader and pipeline errors then reach launcher.log
	system = std::make_unique<SlowSystem>(window, log_file);
	Rml::SetSystemInterface(system.get());
	render = std::make_unique<UiRender>(gpu, window);
	if (!system->last_error.empty())
	{
		fail("the launcher's renderer cannot start: " + system->last_error);
		return false;
	}
	Rml::SetRenderInterface(render.get());
	Rml::SetTextInputHandler(&ime);
	Rml::Initialise();
	rml_inited = true;
	struct Font { const char *file, *family; Rml::Style::FontStyle style; int weight; };
	const Font fonts[] = {
		{"Marcellus-Regular.ttf", "Marcellus", Rml::Style::FontStyle::Normal, 400},
		{"SourceSans3-Regular.ttf", "Source Sans 3", Rml::Style::FontStyle::Normal, 400},
		{"SourceSans3-SemiBold.ttf", "Source Sans 3", Rml::Style::FontStyle::Normal, 600},
	};
	for (const Font& f : fonts)
	{
		SDL_IOStream* io = SDL_IOFromFile((paths.ui + "/fonts/" + f.file).c_str(), "rb");
		size_t size = 0;
		void* bytes = io ? SDL_LoadFile_IO(io, &size, true) : nullptr;
		if (!bytes)
		{
			std::fprintf(stderr, "launcher: font %s missing\n", f.file);
			log_line("launcher: font %s missing", f.file);
			continue;
		}
		font_data.emplace_back(static_cast<Rml::byte*>(bytes), static_cast<Rml::byte*>(bytes) + size);
		SDL_free(bytes);
		Rml::LoadFontFace({font_data.back().data(), font_data.back().size()}, f.family, f.style, Rml::Style::FontWeight(f.weight), f.weight == 400);
	}
	int pw = 0, ph = 0;
	SDL_GetWindowSizeInPixels(window, &pw, &ph);
	if (pw <= 0 || ph <= 0)                      // a hidden window may have no pixels yet
		SDL_GetWindowSize(window, &pw, &ph);
	ctx = Rml::CreateContext("main", {std::max(pw, 1), std::max(ph, 1)});
	if (!ctx)
	{
		fail("cannot create the launcher's RmlUi context");
		return false;
	}
	bind_model();
	Rml::ElementDocument* doc = ctx->LoadDocument(paths.ui + "/launcher.rml");
	if (!doc)
	{
		fail("cannot load " + paths.ui + "/launcher.rml");
		return false;
	}
	doc->Show();
	rescale();
	return true;
}

void App::bind_model()
{
	prompts_read();
	Rml::DataModelConstructor c = ctx->CreateDataModel("sb");
	if (auto h = c.RegisterStruct<CheckRow>())
	{
		h.RegisterMember("text", &CheckRow::text);
		h.RegisterMember("right", &CheckRow::right);
		h.RegisterMember("state", &CheckRow::state);
	}
	if (auto h = c.RegisterStruct<StepRow>())
	{
		h.RegisterMember("num", &StepRow::num);
		h.RegisterMember("name", &StepRow::name);
		h.RegisterMember("note", &StepRow::note);
		h.RegisterMember("right", &StepRow::right);
		h.RegisterMember("state", &StepRow::state);
	}
	if (auto h = c.RegisterStruct<ModRow>())
	{
		h.RegisterMember("name", &ModRow::name);
		h.RegisterMember("note", &ModRow::note);
		h.RegisterMember("kind", &ModRow::kind);
		h.RegisterMember("on", &ModRow::on);
	}
	if (auto h = c.RegisterStruct<MenuRow>())
	{
		h.RegisterMember("label", &MenuRow::label);
		h.RegisterMember("tag", &MenuRow::tag);
		h.RegisterMember("dim", &MenuRow::dim);
	}
	if (auto h = c.RegisterStruct<InfoRow>())
	{
		h.RegisterMember("label", &InfoRow::label);
		h.RegisterMember("value", &InfoRow::value);
		h.RegisterMember("lit", &InfoRow::lit);
	}
	if (auto h = c.RegisterStruct<SettingRow>())
	{
		h.RegisterMember("name", &SettingRow::name);
		h.RegisterMember("note", &SettingRow::note);
		h.RegisterMember("value", &SettingRow::value);
		h.RegisterMember("index", &SettingRow::index);
		h.RegisterMember("bump", &SettingRow::bump);
		h.RegisterMember("off", &SettingRow::off);
	}
	c.RegisterArray<std::vector<CheckRow>>();
	c.RegisterArray<std::vector<StepRow>>();
	c.RegisterArray<std::vector<ModRow>>();
	c.RegisterArray<std::vector<SettingRow>>();
	c.RegisterArray<std::vector<MenuRow>>();
	c.RegisterArray<std::vector<InfoRow>>();
	c.RegisterArray<std::vector<Rml::String>>();
	c.Bind("screen", &screen);
	c.Bind("built", &built);
	c.Bind("menu", &menu);
	c.Bind("title_focus", &title_focus);
	c.Bind("right_kick", &right_kick);
	c.Bind("right_title", &right_title);
	c.Bind("right_desc", &right_desc);
	c.Bind("right_rows", &right_rows);
	c.Bind("version", &version);
	c.Bind("app_name", &app_name);
	c.Bind("stale", &stale);
	c.Bind("status_bad", &status_bad);
	c.Bind("status_title", &status_title);
	c.Bind("status_line", &status_line);
	c.Bind("footer_info", &footer_info);
	c.Bind("update_tag", &update_tag);
	c.Bind("dump", &dump);
	c.Bind("keys_path", &keys_path);
	c.Bind("dump_is_pkg", &dump_is_pkg);
	c.Bind("dump_needs_keys", &dump_needs_keys);
	c.Bind("checking", &checking);
	c.Bind("verified", &verified);
	c.Bind("move_dump", &move_dump);
	c.Bind("dump_modified", &dump_modified);
	c.Bind("accept_modified", &accept_modified);
	c.Bind("checks", &checks);
	c.Bind("building", &building);
	c.Bind("converting", &converting);
	c.Bind("progress", &progress);
	c.Bind("percent", &percent);
	c.Bind("phase", &phase);
	c.Bind("phase_upper", &phase_upper);
	c.Bind("build_aside", &build_aside);
	c.Bind("build_line", &build_line);
	c.Bind("forest_src", &forest_src);
	c.Bind("show_log", &show_log);
	c.Bind("build_error", &build_error);
	c.Bind("steps", &steps);
	c.Bind("log", &log);
	c.Bind("mods", &mods);
	c.Bind("mods_summary", &mods_summary);
	c.Bind("mods_error", &mods_error);
	c.Bind("mods_rebuild", &mods_rebuild);
	c.Bind("settings", &settings);
	c.Bind("tab", &tab);
	c.Bind("row_count", &row_count);
	c.Bind("leaving", &leaving);
	c.Bind("tex_note", &tex_note);
	c.Bind("tex_action", &tex_action);
	c.Bind("tex_switch", &tex_switch);
	c.Bind("tex_remove", &tex_remove);
	c.Bind("shortcut_note", &shortcut_note);
	c.Bind("vendor_note", &vendor_note);
	c.Bind("vendor_why", &vendor_why);
	c.Bind("get_dlss", &get_dlss);
	c.Bind("get_fsr4", &get_fsr4);
	c.Bind("get_xess", &get_xess);
	c.Bind("vendor_row", &vendor_row);
	// footer hints in slate ink (#46586e)
	c.BindFunc("glyph_ok", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=enter&c=46586e" : prompts == 2 ? "gen:glyph?n=cross&c=46586e" : "gen:glyph?n=a&c=46586e"); });
	c.BindFunc("glyph_back", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=esc&c=46586e" : prompts == 2 ? "gen:glyph?n=circle&c=46586e" : "gen:glyph?n=b&c=46586e"); });
	c.BindFunc("glyph_tab_l", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=key&t=Q&c=46586e" : prompts == 1 ? "gen:glyph?n=bumper&t=L&c=46586e" : prompts == 2 ? "gen:glyph?n=bumper&t=L1&c=46586e" : "gen:glyph?n=bumper&t=LB&c=46586e"); });
	c.BindFunc("glyph_tab_r", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=key&t=E&c=46586e" : prompts == 1 ? "gen:glyph?n=bumper&t=R&c=46586e" : prompts == 2 ? "gen:glyph?n=bumper&t=R1&c=46586e" : "gen:glyph?n=bumper&t=RB&c=46586e"); });
	c.BindFunc("glyph_change", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=arrows&c=46586e" : "gen:glyph?n=dpad&c=46586e"); });
	c.BindFunc("badge_ok", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "›" : prompts == 2 ? "×" : "A"); });

	auto arg_int = [](const Rml::VariantList& a, size_t i) { return i < a.size() ? a[i].Get<int>() : 0; };
	c.BindEventCallback("go", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		if (!a.empty())
			go(a[0].Get<Rml::String>());
	});
	c.BindEventCallback("play", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { want_play = true; });
	c.BindEventCallback("menu", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		const int i = arg_int(a, 0);
		if (i < 0 || i >= int(menu.size()))
			return;
		const std::string act = menu[size_t(i)].action;
		if (act == "play")
			want_play = true;
		else if (act == "update")
		{
			if (!runner.running())
				update::start(paths);
			else
				go(job == Job::verify ? "setup" : "build");
		}
		else if (act == "quit")
			running = false;
		else
			go(act == "build" && runner.running() && job == Job::verify ? "setup" : act);
	});
	c.BindEventCallback("update", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		if (!runner.running())
			update::start(paths);
	});
	c.BindEventCallback("quit", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { running = false; });
	c.BindEventCallback("tab", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { set_tab(arg_int(a, 0)); });
	c.BindEventCallback("convert_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { convert_textures(); });
	c.BindEventCallback("switch_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { switch_textures(); });
	c.BindEventCallback("remove_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { remove_textures(); });
	c.BindEventCallback("get_dlss", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("nvidia"); });
	c.BindEventCallback("get_fsr4", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("amd"); });
	c.BindEventCallback("get_xess", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("intel"); });
	c.BindEventCallback("create_shortcut", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		std::string top = paths.repo + "/" LAUNCHER_NAME SB_EXE, said;
		const char* desktop = SDL_GetUserFolder(SDL_FOLDER_DESKTOP);
		create_shortcut(desktop ? desktop : "", is_program(top) ? top : paths.self, paths.ui + "/img/icon.png", &said);
		shortcut_note = said;
		model.DirtyVariable("shortcut_note");
	});
	c.BindEventCallback("browse", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { browse(); });
	c.BindEventCallback("browse_pkg", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { browse_pkg(); });
	c.BindEventCallback("browse_keys", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { browse_keys(); });
	c.BindEventCallback("check_dump", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { check_dump(); });
	c.BindEventCallback("toggle_move", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		move_dump = !move_dump;
		model.DirtyVariable("move_dump");
	});
	c.BindEventCallback("toggle_accept_modified", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		if (runner.running())
			return;
		accept_modified = !accept_modified;
		model.DirtyVariable("accept_modified");
		check_dump();
	});
	c.BindEventCallback("start_build", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { start_build(); });
	c.BindEventCallback("stop_build", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { runner.stop(); });
	c.BindEventCallback("toggle_log", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		show_log = !show_log;
		model.DirtyVariable("show_log");
	});
	c.BindEventCallback("open_mods", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		SetupState st = SetupState::read(paths.build);
		std::string dir = st.mods_dir.empty() ? paths.mods : st.mods_dir;
		make_dir(dir);
		SDL_OpenURL(((dir[0] == '/' ? "file://" : "file:///") + dir).c_str());
	});
	c.BindEventCallback("toggle_mod", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { toggle_mod(arg_int(a, 0)); });
	c.BindEventCallback("setting", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		step_setting(arg_int(a, 0), arg_int(a, 1));
	});
	model = c.GetModelHandle();
}

int App::run()
{
	double drawn_at = 0;
	bool input = false;
	while (running)
	{
		SDL_Event ev;
		const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
		const double frame = 1 / double(mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60);
		const int due = std::max(0, int(std::ceil((drawn_at + frame - now_seconds()) * 1000)));
		const int wait = input || ctx->GetNextUpdateDelay() <= 0 ? due : runner.running() ? 30 : 50;
		if (SDL_WaitEventTimeout(&ev, wait))
		{
			input = true;
			handle(ev);
			while (running && SDL_PollEvent(&ev))
				handle(ev);
		}
		tick();
		std::string tag, message;
		if (want_play && (!play_only || after_switch || SDL_GetTicks() >= 5000 || update::state(tag, message) != update::State::checking))
		{
			want_play = false;
			play();
		}
		if (now_seconds() < drawn_at + frame)
			continue;
		drawn_at = now_seconds();
		input = false;
		draw();
	}
	if (runner.running())
		runner.stop();
	release_window();
	if (window)
	{
		SDL_DestroyWindow(window);
		window = nullptr;
	}
	close_log();
	SDL_Quit();
	std::string tag, message;
	if (update::state(tag, message) == update::State::done)
		update::restart(paths);
	return 0;
}

static Rml::Element* control_of(Rml::Element* e)
{
	while (e && e->GetComputedValues().tab_index() != Rml::Style::TabIndex::Auto)
		e = e->GetParentNode();
	return e;
}

void App::draw()
{
	ctx->Update();
	const bool placed = want_focus;
	if (want_focus)
	{
		want_focus = false;
		focus_first();
		ctx->Update();
	}
	if (Rml::Element* f = control_of(ctx->GetFocusElement()); f != last_focus)
	{
		if (f && !placed)
			sound(0);
		last_focus = f;
		if (f && screen == "title" && f->HasAttribute("menu-idx"))
		{
			const int idx = f->GetAttribute<int>("menu-idx", 0);
			if (idx != title_focus && idx >= 0 && idx < int(menu.size()))
			{
				title_focus = idx;
				update_title_right();
				ctx->Update();
			}
		}
	}
	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(gpu);
	if (!cmd)
	{
		if (!draw_err_logged)
			draw_err_logged = true, log_line("launcher: SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
		return;
	}
	SDL_GPUTexture* target = nullptr;
	Uint32 w = 0, h = 0;
	const bool ok = SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &target, &w, &h);
	if (!ok || !target)
	{                                            // no target alone is no error: the window is hidden or minimised
		if (!ok && !draw_err_logged)
			draw_err_logged = true, log_line("launcher: SDL_WaitAndAcquireGPUSwapchainTexture failed: %s", SDL_GetError());
		SDL_CancelGPUCommandBuffer(cmd);
		return;
	}
	const char* shot = std::getenv("LAUNCHER_SHOT");
	const bool capture = shot && *shot && frames_drawn >= 28;
	SDL_GPUTexture* off = nullptr;
	SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(gpu, window);
	if (capture)
	{
		SDL_GPUTextureCreateInfo ti{};
		ti.type = SDL_GPU_TEXTURETYPE_2D;
		ti.format = fmt;
		ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		ti.width = w;
		ti.height = h;
		ti.layer_count_or_depth = 1;
		ti.num_levels = 1;
		off = SDL_CreateGPUTexture(gpu, &ti);
	}
	SDL_GPUTexture* draw_tgt = off ? off : target;
	SDL_GPUColorTargetInfo clear{};
	clear.texture = draw_tgt;
	clear.clear_color = {238 / 255.f, 235 / 255.f, 227 / 255.f, 1}; // warm parchment paper #eeebe3
	clear.load_op = SDL_GPU_LOADOP_CLEAR;
	clear.store_op = SDL_GPU_STOREOP_STORE;
	if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr))
		SDL_EndGPURenderPass(pass);
	render->BeginFrame(cmd, draw_tgt, w, h);
	ctx->Render();
	render->EndFrame();
	if (off)
	{
		SDL_GPUTransferBufferCreateInfo tbi{};
		tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		tbi.size = w * h * 4;
		SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(gpu, &tbi);
		if (tb)
		{
			SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
			SDL_GPUTextureRegion src{};
			src.texture = off;
			src.w = w;
			src.h = h;
			src.d = 1;
			SDL_GPUTextureTransferInfo dst{};
			dst.transfer_buffer = tb;
			dst.pixels_per_row = w;
			dst.rows_per_layer = h;
			SDL_DownloadFromGPUTexture(cp, &src, &dst);
			SDL_EndGPUCopyPass(cp);
			SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
			if (fence)
			{
				SDL_WaitForGPUFences(gpu, true, &fence, 1);
				SDL_ReleaseGPUFence(gpu, fence);
			}
			if (void* map = SDL_MapGPUTransferBuffer(gpu, tb, false))
			{
				const bool bgra = fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
				write_bmp_rgba(shot, static_cast<const uint8_t*>(map), int(w), int(h), bgra);
				SDL_UnmapGPUTransferBuffer(gpu, tb);
			}
			SDL_ReleaseGPUTransferBuffer(gpu, tb);
		}
		else
			SDL_SubmitGPUCommandBuffer(cmd);
		SDL_ReleaseGPUTexture(gpu, off);
		running = false;
		return;
	}
	SDL_SubmitGPUCommandBuffer(cmd);
	frames_drawn++;
}

void App::rescale()
{
	int pw = 0, ph = 0;
	SDL_GetWindowSizeInPixels(window, &pw, &ph);
	if (pw <= 0 || ph <= 0)
		return;
	ctx->SetDimensions({pw, ph});
	ctx->SetDensityIndependentPixelRatio(std::max(0.25f, std::min(pw / LAYOUT_W, ph / LAYOUT_H)));
}

void App::focus_first()
{
	Rml::ElementDocument* doc = ctx->GetDocument(0);
	if (!doc)
		return;
	Rml::ElementList list;
	doc->GetElementsByClassName(list, "autofocus");
	for (Rml::Element* e : list)
		if (e->IsVisible(true) && e->Focus(true))
			return;
}

// ---------------------------------------------------------------------------------------------------- input
void App::prompts_read()
{
	const std::string shown = ini_get(paths.config + "/controllers.ini", "general", "button_prompts", "auto");
	const int f = shown == "switch" ? 1 : shown == "playstation" ? 2 : shown == "xbox" ? 3 : shown == "keyboard" ? 4 : 0;
	prompts_fixed = false;
	if (f)
		prompts_use(f);
	else if (!pads.empty())
		prompts_use(pads.back());
	else
		prompts_use(4);
	prompts_fixed = f != 0;
}

void App::prompts_use(int family)
{
	if (prompts_fixed || family == prompts)
		return;
	prompts = family;
	if (model)
	{
		for (const char* g : {"glyph_ok", "glyph_back", "glyph_tab_l", "glyph_tab_r", "glyph_change", "badge_ok"})
			model.DirtyVariable(g);
	}
}

void App::prompts_use(SDL_Gamepad* pad)
{
	if (!pad)
		return;
	const SDL_GamepadType t = SDL_GetGamepadType(pad);
	if (t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5)
		prompts_use(2);
	else if (t == SDL_GAMEPAD_TYPE_XBOX360 || t == SDL_GAMEPAD_TYPE_XBOXONE)
		prompts_use(3);
	else if (t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT
		|| t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT || t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR
		|| t == SDL_GAMEPAD_TYPE_GAMECUBE)
		prompts_use(1);
	else
	{	// Steam Deck, Steam Virtual Gamepad and generic pads: by what the bottom button says on it
		const SDL_GamepadButtonLabel south = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_SOUTH);
		prompts_use(south == SDL_GAMEPAD_BUTTON_LABEL_CROSS ? 2
			: south == SDL_GAMEPAD_BUTTON_LABEL_A ? 3 : 1);
	}
}

static bool is_nav_key(Rml::Input::KeyIdentifier k)
{
	using namespace Rml::Input;
	return k == KI_RETURN || k == KI_ESCAPE || k == KI_UP || k == KI_DOWN
		|| k == KI_LEFT || k == KI_RIGHT || k == KI_Q || k == KI_E;
}

void App::handle(SDL_Event& ev)
{
	switch (ev.type)
	{
	case SDL_EVENT_QUIT: running = false; return;
	case SDL_EVENT_GAMEPAD_ADDED:
		if (SDL_Gamepad* p = SDL_OpenGamepad(ev.gdevice.which))
		{
			pads.push_back(p);
			prompts_use(p);
		}
		refresh_title();
		return;
	case SDL_EVENT_GAMEPAD_REMOVED:
		for (auto it = pads.begin(); it != pads.end();)
			it = SDL_GetGamepadID(*it) == ev.gdevice.which ? (SDL_CloseGamepad(*it), pads.erase(it)) : it + 1;
		if (pads.empty())
			prompts_use(4);
		refresh_title();
		return;
	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
	{
		SDL_Gamepad* pad = SDL_GetGamepadFromID(ev.gbutton.which);
		prompts_use(pad);
		auto button = SDL_GamepadButton(ev.gbutton.button);
		SDL_GamepadButtonLabel label = pad ? SDL_GetGamepadButtonLabel(pad, button) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
		using namespace Rml::Input;
		KeyIdentifier k = KI_UNKNOWN;
		if (label == SDL_GAMEPAD_BUTTON_LABEL_A || label == SDL_GAMEPAD_BUTTON_LABEL_CROSS)
			k = KI_RETURN;
		else if (label == SDL_GAMEPAD_BUTTON_LABEL_B || label == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE)
			k = KI_ESCAPE;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_UP)
			k = KI_UP;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_DOWN)
			k = KI_DOWN;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_LEFT)
			k = KI_LEFT;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT)
			k = KI_RIGHT;
		else if (button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)
			k = KI_Q;
		else if (button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)
			k = KI_E;
		if (k == KI_UNKNOWN)
			return;
		// Steam Deck / Steam Input can mirror one press across the Steam Virtual Gamepad and the physical pad, or across a
		// pad and Desktop-mode keyboard chords: the same move from another source within 60 ms is dropped
		const Uint64 now = SDL_GetTicks();
		if (k == last_nav_key && now - last_nav_ms < 60 && (!last_nav_from_pad || last_nav_pad != ev.gbutton.which))
			return;
		last_nav_key = k;
		last_nav_ms = now;
		last_nav_pad = ev.gbutton.which;
		last_nav_from_pad = true;
		if (k == KI_ESCAPE)
			back();
		else
			key(k);
		return;
	}
	case SDL_EVENT_GAMEPAD_AXIS_MOTION:
		if (std::abs(int(ev.gaxis.value)) > 16384)
			prompts_use(SDL_GetGamepadFromID(ev.gaxis.which));
		return;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		prompts_use(4);
		if (ev.button.button == SDL_BUTTON_LEFT && hint_click(ev.button.x * SDL_GetWindowPixelDensity(window)))
			return;
		break;
	case SDL_EVENT_KEY_DOWN:
	{
		Rml::Element* f = ctx->GetFocusElement();
		const bool in_input = f && f->GetTagName() == "input";
		Rml::Input::KeyIdentifier k = RmlSDL::ConvertKey(int(ev.key.key));
		if (!in_input && is_nav_key(k))
		{
			const Uint64 now = SDL_GetTicks();
			if (k == last_nav_key && last_nav_from_pad && now - last_nav_ms < 60)
				return;
			last_nav_key = k;
			last_nav_ms = now;
			last_nav_pad = 0;
			last_nav_from_pad = false;
		}
		prompts_use(4);
		if (in_input)
			typed = true;
		if (k == Rml::Input::KI_ESCAPE)
		{
			back();
			return;
		}
		if (key(k))
			return;
		break;
	}
	default: break;
	}
	RmlSDL::InputEventHandler(ctx, window, ev);
	if (ev.type == SDL_EVENT_MOUSE_MOTION)
		hover_focus();
	if (Rml::Element* f = ctx->GetFocusElement(); (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_TEXT_INPUT) && f && f->GetTagName() == "input")
		typed = true;
	if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || ev.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
		rescale();
}

bool App::hint_click(float x)
{
	Rml::Element* e = ctx->GetHoverElement();
	while (e && !e->HasAttribute("key"))
		e = e->GetParentNode();
	if (!e)
		return false;
	using namespace Rml::Input;
	const Rml::String k = e->GetAttribute<Rml::String>("key", "");
	if (k == "back")
		back();
	else if (k == "change")
	{
		Rml::Element* g = e->GetFirstChild();
		key(g && x < g->GetAbsoluteOffset(Rml::BoxArea::Border).x + g->GetOffsetWidth() / 2 ? KI_LEFT : KI_RIGHT);
	}
	else
		key(k == "q" ? KI_Q : k == "e" ? KI_E : KI_RETURN);
	return true;
}

void App::hover_focus()
{
	Rml::Element* h = control_of(ctx->GetHoverElement());
	Rml::Element* f = control_of(ctx->GetFocusElement());
	if (h && h != f && h->IsVisible(true) && h->GetTagName() != "input" && !(typed && f && f->GetTagName() == "input"))
		h->Focus(false);
}

bool App::key(Rml::Input::KeyIdentifier k)
{
	using namespace Rml::Input;
	Rml::Element* focus = ctx->GetFocusElement();
	Rml::Element* control = focus;
	while (control && control->GetComputedValues().tab_index() != Rml::Style::TabIndex::Auto)
		control = control->GetParentNode();
	if (!control || !control->IsVisible(true))
	{
		if (k == KI_UP || k == KI_DOWN || k == KI_RETURN || k == KI_NUMPADENTER)
		{
			Rml::Element* row = focus;
			while (row && !row->IsClassSet("tex"))
				row = row->GetParentNode();
			Rml::ElementList side;
			if (row)
				row->GetElementsByClassName(side, "side");
			for (Rml::Element* e : side)
				if (e->IsVisible(true) && e->Focus(true))
					return true;
			focus_first();
			return true;
		}
		focus = control = nullptr;
	}
	bool editing = focus && focus->GetTagName() == "input";
	if ((k == KI_RETURN || k == KI_NUMPADENTER) && focus && !editing && focus != ctx->GetDocument(0))
	{
		focus->Click();
		return true;
	}
	if ((k == KI_LEFT || k == KI_RIGHT) && control && control->IsClassSet("side"))
	{
		Rml::Element* e = control;
		do
			e = k == KI_LEFT ? e->GetPreviousSibling() : e->GetNextSibling();
		while (e && !(e->IsClassSet("side") && e->IsVisible(true)));
		if (e)
			e->Focus(true);
		return true;
	}
	if ((k == KI_Q || k == KI_E) && screen == "settings" && !editing)
	{
		set_tab(tab + (k == KI_Q ? -1 : 1));
		return true;
	}
	if ((k == KI_LEFT || k == KI_RIGHT) && control && control->IsClassSet("setting"))
	{
		step_setting(std::atoi(control->GetAttribute<Rml::String>("index", "0").c_str()), k == KI_LEFT ? -1 : 1);
		return true;
	}
	ctx->ProcessKeyDown(k, RmlSDL::GetKeyModifierState());
	ctx->ProcessKeyUp(k, RmlSDL::GetKeyModifierState());
	return true;
}

void App::back()
{
	Rml::Element* focus = ctx->GetFocusElement();
	if (focus && focus->GetTagName() == "input")
	{
		focus->Blur();
		return;
	}
	if (screen != "title")
		go("title");
}

// ---------------------------------------------------------------------------------------------------- screens
void App::go(const Rml::String& to)
{
	if (to != screen && !screen.empty() && !std::getenv("LAUNCHER_SCREEN"))
	{
		next_screen = to;
		if (!leaving)
			sound(to == "title" ? 2 : 1);
		if (!leaving) { leaving = true; leave_at = system->GetElapsedTime(); model.DirtyVariable("leaving"); }
		return;
	}
	go_now(to);
}
void App::go_now(const Rml::String& to)
{
	leaving = false;
	typed = false;
	model.DirtyVariable("leaving");
	screen = to;
	if (to == "title")
		refresh_title();
	else if (to == "mods")
		refresh_mods();
	else if (to == "settings")
		refresh_settings();
	else if (to == "build")
		refresh_build();
	else if (to == "setup")
		update_dump_kind();
	model.DirtyVariable("screen");
	want_focus = true;
}

void App::update_dump_kind()
{
	dump_is_pkg = has_pkg_ext(dump);
	dump_needs_keys = dump_is_pkg && lower_ext(dump) != ".nup";
	if (dump_needs_keys && keys_path.empty())
	{
		auto argv = build_command(paths.repo, "find-keys");
		if (!argv.empty())
		{
			argv.push_back("--dump");
			argv.push_back(dump);
			int code = 1;
			std::string out = run_capture(argv, paths.repo, &code);
			while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
				out.pop_back();
			if (code == 0 && !out.empty())
				keys_path = out;
		}
	}
	if (model)
	{
		model.DirtyVariable("dump_is_pkg");
		model.DirtyVariable("dump_needs_keys");
		model.DirtyVariable("keys_path");
	}
}

void App::update_title_right()
{
	const std::string act = (title_focus >= 0 && title_focus < int(menu.size())) ? menu[size_t(title_focus)].action : "play";
	right_rows.clear();
	if (act == "play")
	{
		right_kick = "CHAPTER ONE";
		right_title = "Play";
		right_desc = status_bad ? status_line : "Open the book where you left off. The game starts from the native copy built from your own dump.";
		right_rows.push_back({"Your game", stale ? "REBUILD" : status_title, !stale && !status_bad});
		right_rows.push_back({"Mods", mods_on_count > 0 ? std::to_string(mods_on_count) + " ON" : "NONE", mods_on_count > 0});
		right_rows.push_back({"Built", when_built_str.empty() ? "NOT YET" : when_built_str, !when_built_str.empty()});
	}
	else if (act == "setup")
	{
		right_kick = built ? "YOUR COPY" : "FIRST CHAPTER";
		right_title = built ? "Your Dump" : "Set Up";
		right_desc = "Point Storybook at your own Bayonetta Origins dump: its .nup (no keys needed), a folder with exefs and romfs, or its .xci / .nsp with your console's prod.keys.";
		right_rows.push_back({"Game copy", built ? "BUILT" : "NOT BUILT", built});
		right_rows.push_back({"Dump", dump.empty() ? "NOT CHOSEN" : "SET", !dump.empty()});
	}
	else if (act == "mods")
	{
		right_kick = "CHAPTER TWO";
		right_title = "Mods";
		right_desc = "Enable or disable code patches (.pchtxt, .ips) and RomFS data packs stored in your mods folder.";
		right_rows.push_back({"Active mods", mods_on_count > 0 ? std::to_string(mods_on_count) + " ON" : "NONE", mods_on_count > 0});
	}
	else if (act == "settings")
	{
		right_kick = "CHAPTER THREE";
		right_title = "Settings";
		right_desc = "Adjust display, resolution scale, HDR, prompts and controls. Changes save immediately to graphics.ini and controllers.ini.";
		right_rows.push_back({"Input", pads.empty() ? "KEYBOARD & MOUSE" : "CONTROLLER", true});
		right_rows.push_back({"In-game menu", "F1 / START + SELECT", true});
	}
	else if (act == "build")
	{
		right_kick = "CHAPTER FOUR";
		right_title = "Rebuild";
		right_desc = "Re-run the recompilation steps on your dump. Only changed files are compiled again.";
		right_rows.push_back({"Status", building ? "BUILDING" : built ? "READY" : "NOT BUILT", built});
	}
	else if (act == "update")
	{
		right_kick = "NEW EDITION";
		right_title = "Update";
		right_desc = status_line;
		right_rows.push_back({"Available", update_tag, true});
	}
	else
	{
		right_kick = "CLOSE THE BOOK";
		right_title = "Quit";
		right_desc = "Close Storybook and return to the desktop.";
	}
	if (model)
	{
		model.DirtyVariable("title_focus");
		model.DirtyVariable("right_kick");
		model.DirtyVariable("right_title");
		model.DirtyVariable("right_desc");
		model.DirtyVariable("right_rows");
	}
}

void App::refresh_title()
{
	built = file_exists(paths.build + "/" + GAME_EXE) && file_exists(paths.build + "/" + GAME_LIB) &&
		file_exists(paths.repo + "/targets/exefs/main.elf");
	std::string built_version;
	std::getline(std::ifstream(paths.build + "/" BUILT_VERSION), built_version);
	stale = built && std::strcmp(SB_VERSION, "dev build") != 0 && built_version != SB_VERSION;
	status_bad = false;
	std::string tag, message;
	const update::State us = update::state(tag, message);
	update_tag = us == update::State::available || us == update::State::failed ? tag : "";

	when_built_str.clear();
	if (built)
	{
		struct stat st;
		char when[64] = "";
		if (stat((paths.build + "/" + GAME_LIB).c_str(), &st) == 0)
			if (const std::tm* tm = std::localtime(&st.st_mtime))
				std::strftime(when, sizeof when, "%e %b", tm);
		when_built_str = when[0] == ' ' ? when + 1 : when;
	}
	if (us == update::State::working)
	{
		status_title = "UPDATING";
		status_line = message;
	}
	else if (us == update::State::failed)
	{
		status_bad = true;
		status_title = "UPDATE FAILED";
		status_line = message;
	}
	else if (runner.running() && (job == Job::build || (job == Job::textures && !stale)))
	{
		status_title = job == Job::build ? "BUILDING" : "CONVERTING";
		status_line = job == Job::textures ? "Converting textures. Play stops it and starts the game."
			: built ? "Building. Play shows how far it is." : "Building. Close the window any time; it resumes.";
	}
	else if (stale)
	{
		status_title = "UPDATED";
		status_line = "Now " SB_VERSION ". Rebuild before you play.";
	}
	else if (returned_code > 0)
	{
		status_bad = true;
		status_title = "STOPPED";
		status_line = "The game exited with code " + std::to_string(returned_code) + ". Its log is in build/run.";
	}
	else if (built && us == update::State::available)
	{
		status_title = "READY";
		status_line = tag + " is available. Update installs it; Play starts this version.";
	}
	else if (built)
	{
		status_title = "READY";
		status_line = returned_code == 0 ? "Welcome back." : "Ready to play.";
	}
	else
	{
		status_title = "NOT BUILT";
		status_line = "Set up your dump to build and play.";
	}
	mods_on_count = 0;
	const SetupState st = SetupState::read(paths.build);
	std::string mods_err;
	for (const ModEntry& m : list_mods(paths, st.mods_dir.empty() ? paths.mods : st.mods_dir, mods_err))
		mods_on_count += m.on;

	footer_info = std::string(APP_NAME " " SB_VERSION " · unofficial · built from your own copy");
	version = SB_VERSION;

	menu.clear();
	if (built)
		menu.push_back({"Play", stale ? "REBUILD" : status_title, "play", false});
	else
		menu.push_back({"Set Up", "FIRST RUN", "setup", false});
	menu.push_back({"Mods", mods_on_count > 0 ? std::to_string(mods_on_count) + " ON" : "", "mods", false});
	menu.push_back({"Settings", "", "settings", false});
	if (built)
	{
		menu.push_back({"Your Dump", "", "setup", false});
		menu.push_back({"Rebuild", "", "build", false});
	}
	if (!update_tag.empty() && us != update::State::working)
		menu.push_back({"Update", "NEW", "update", false});
	menu.push_back({"Quit", "", "quit", true});

	if (title_focus >= int(menu.size()))
		title_focus = 0;
	update_title_right();

	model.DirtyVariable("built");
	model.DirtyVariable("stale");
	model.DirtyVariable("status_bad");
	model.DirtyVariable("status_title");
	model.DirtyVariable("status_line");
	model.DirtyVariable("footer_info");
	model.DirtyVariable("update_tag");
	model.DirtyVariable("menu");
	model.DirtyVariable("version");
}

void App::refresh_build()
{
	if (job == Job::textures && runner.running())
	{
		building = true;
		converting = true;
		progress = runner.to_compile > 0 ? float(runner.compiled) / float(runner.to_compile) : 0;
		percent = int(progress * 100 + .5f);
		phase = "converting textures";
		phase_upper = "CONVERTING";
		const int bucket = (percent / 2) * 2;
		forest_src = "gen:pb_forest?p=" + std::to_string(bucket);
		build_aside = "archive " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " · " + minutes(now_seconds() - runner.started_at) + " so far";
		build_line = stale ? "Converting textures. Stop it to rebuild; Settings continues later."
			: "Converting textures. Play stops it; Settings continues later.";
		log.clear();
		for (size_t i = runner.lines.size() > 7 ? runner.lines.size() - 7 : 0; i < runner.lines.size(); i++)
			log.push_back(runner.lines[i]);
		for (const char* v : {"progress", "percent", "building", "converting", "phase", "phase_upper", "forest_src", "build_aside", "build_line", "log", "build_error"})
			model.DirtyVariable(v);
		return;
	}
	const SetupState st = SetupState::read(paths.build);
	const auto& all = BuildRunner::steps();
	const bool run = job == Job::build && runner.running();
	const int cur = run ? step_index(runner.current) : -1;
	auto is_done = [&](const std::string& s) {
		const bool ran = std::find(runner.done.begin(), runner.done.end(), s) != runner.done.end();
		if (run)
			return cur >= 0 ? step_index(s) < cur : ran;
		return st.has(s) || ran;
	};
	progress = 0;
	for (const std::string& s : all)
		if (is_done(s))
			progress += weight(s);
	if (run && runner.current == "compile" && runner.to_compile > 0)
		progress += weight("compile") * runner.compiled / runner.to_compile;
	const bool complete = !run && std::all_of(all.begin(), all.end(), is_done);
	if (complete)
		progress = 1;
	progress = std::clamp(progress, 0.f, 1.f);
	percent = int(progress * 100 + .5f);

	steps.clear();
	for (const Group& g : groups())
	{
		StepRow r{g.num, g.name, g.note, "", "wait"};
		bool all_done = std::all_of(g.steps.begin(), g.steps.end(), is_done);
		bool here = run && std::find(g.steps.begin(), g.steps.end(), runner.current) != g.steps.end();
		bool failed = !run && std::find(g.steps.begin(), g.steps.end(), runner.failed) != g.steps.end();
		if (failed)
		{
			r.state = "fail";
			r.right = "STOPPED";
		}
		else if (here)
		{
			r.state = "run";
			if (runner.current == "compile" && runner.to_compile > 0)
				r.right = std::to_string(runner.compiled) + " / " + std::to_string(runner.to_compile);
			else
				r.right = upper_str(phase_of(runner.current));
		}
		else if (all_done)
			r.state = "done";
		steps.push_back(r);
	}
	if (const char* d = std::getenv("LAUNCHER_BUILD_DEMO"))
	{
		const int n = std::atoi(d);
		for (int i = 0; i < int(steps.size()); i++)
		{
			steps[i].state = i < n ? "done" : i == n ? "run" : "wait";
			steps[i].right = i == n ? "242 / 448" : "";
		}
		progress = std::clamp(float(n) / float(steps.size()) + 0.08f, 0.f, 1.f);
		percent = int(progress * 100 + .5f);
	}
	building = run;
	converting = false;
	phase = run ? phase_of(runner.current) : complete ? "ready" : !runner.failed.empty() ? "stopped" : progress > 0 ? "paused" : "ready";
	if (std::getenv("LAUNCHER_BUILD_DEMO"))
		phase = "compiling";
	phase_upper = upper_str(phase);
	const int bucket = (percent / 2) * 2;
	forest_src = "gen:pb_forest?p=" + std::to_string(bucket);
	build_aside = run ? "Step " + std::to_string(std::max(cur, 0) + 1) + " of " + std::to_string(BuildRunner::steps().size()) + " · " + minutes(now_seconds() - runner.started_at) + " elapsed"
		: complete ? "The forest is complete. Your copy is ready to play."
		: "The forest fills in as the game is built.";
	if (run || std::getenv("LAUNCHER_BUILD_DEMO"))
		build_line.clear();
	else
		build_line = complete ? (stale ? "Built by an older version. Rebuild to update." : "Built from your dump. Ready to play.")
			: !runner.failed.empty() ? "The build stopped. Show the log to see why, then try again."
			: progress > 0 ? "Paused part way. Build resumes from where it stopped." : "Ready to build from your dump.";
	log.clear();
	if (job == Job::build || !runner.lines.empty())
		for (size_t i = runner.lines.size() > 7 ? runner.lines.size() - 7 : 0; i < runner.lines.size(); i++)
			log.push_back(runner.lines[i]);
	for (const char* v : {"progress", "percent", "steps", "building", "converting", "phase", "phase_upper", "forest_src", "build_aside", "build_line", "log", "build_error"})
		model.DirtyVariable(v);
}

void App::refresh_mods()
{
	SetupState st = SetupState::read(paths.build);
	std::string error;
	mod_entries = list_mods(paths, st.mods_dir.empty() ? paths.mods : st.mods_dir, error);
	mods.clear();
	int on = 0, code_on = 0;
	for (const ModEntry& m : mod_entries)
	{
		mods.push_back({m.label, m.note.empty() ? (m.code ? (m.data ? "Code patches and data files" : "Code patches") : "Data files, read at start") : m.note,
			m.code ? (m.data ? "CODE + DATA" : "CODE") : "DATA", m.on});
		on += m.on;
		code_on += m.on && m.code;
	}
	mods_error = error;
	mods_summary = mods.empty() ? "No mods found yet." : std::to_string(on) + (on == 1 ? " mod on, " : " mods on, ") + std::to_string(code_on) +
		" in code.";
	for (const char* v : {"mods", "mods_error", "mods_summary", "mods_rebuild"})
		model.DirtyVariable(v);
}

void App::toggle_mod(int index)
{
	if (index < 0 || index >= int(mod_entries.size()))
		return;
	ModEntry& m = mod_entries[size_t(index)];
	m.on = !m.on;
	ini_set(paths.config + "/mods.ini", "mods", m.key, m.on ? "on" : "off");
	if (m.code)
		mods_rebuild = true;
	refresh_mods();
	sound(0);
}

void App::refresh_settings(int bumped)
{
	for (int n = 0; n < 64; n++)
		if (n != bumped)
			bump_count[n] = 0;
	settings.clear();
	const auto& defs = setting_defs();
	for (size_t n = 0; n < defs.size(); n++)
	{
		const SettingDef& d = defs[n];
		if (d.tab != tab)
			continue;
		std::string v = read_setting(paths.config, d);
		int i = option_index(d, v);
		std::string shown = i >= 0 ? d.options[size_t(i)].second : v;
		if (i < 0 && !std::strcmp(d.key, "frame_rate"))
		{
			char* e = nullptr;
			long fps = std::strtol(v.c_str(), &e, 10);
			if (e != v.c_str() && !*e)
				shown = std::to_string(std::clamp(int(fps), 60, 960)) + " fps";
		}
		if (i >= 0 && !std::strcmp(d.key, "resolution_scale") && same_value(ini_get(paths.config + "/graphics.ini", "", "console_mode", "docked"), "handheld"))   // the runtime reads console_mode without case
			shown = std::to_string(int(std::atof(v.c_str()) * 720 + 0.5)) + "p";   // the names are docked heights; handheld scenes are 720 high
		const int b = n < 64 ? bump_count[n] : 0;   // the value nudges the way it went; two names a direction, so a second change the same way starts it again
		settings.push_back({d.name, d.note, shown, int(n),
			b == 0 ? Rml::String("none") : Rml::String("0.22s cubic-out bump-") + (b < 0 ? "l" : "r") + (std::abs(b) % 2 ? "-a" : "-b"), setting_off(paths.config, d)});
	}
	model.DirtyVariable("settings");
	if (row_count != int(settings.size()))
	{
		row_count = int(settings.size());
		model.DirtyVariable("row_count");
	}

	namespace fs = std::filesystem;
	const std::string dir = paths.build + "/cache/bc7";
	std::error_code ec;
	const double used = folder_bytes(dir), need = TEX_NEED;
	const double room = double(fs::space(paths.build, ec).available);
	const bool complete = file_exists(dir + "/complete");
	const bool on = ini_get(paths.config + "/graphics.ini", "", "bc7_textures", "on") == "on";
	char note[320];
	if (complete && !on)
		std::snprintf(note, sizeof note, "Turned off: %.1f GB kept in build/cache/bc7.", used / 1e9);
	else if (complete)
		std::snprintf(note, sizeof note, "In use: %.1f GB in build/cache/bc7.", used / 1e9);
	else if (room + used < need)
		std::snprintf(note, sizeof note, "Needs about %.0f GB free (%.1f GB available).", need / 1e9, room / 1e9);
	else if (used > 0)
		std::snprintf(note, sizeof note, "Stopped part way, %.1f GB so far.", used / 1e9);
	else
		std::snprintf(note, sizeof note, "Optional BC7 texture pack (%.0f GB free).", room / 1e9);
	tex_note = TEXTURES ? note : "";
	tex_action = !TEXTURES || !built || complete || room + used < need ? "" : used > 0 ? "CONTINUE" : "CONVERT";
	tex_remove = TEXTURES && used > 0;
	tex_switch = !TEXTURES || !complete ? "" : on ? "Turn off" : "Turn on";
	for (const char* v : {"tex_note", "tex_action", "tex_remove", "tex_switch"})
		model.DirtyVariable(v);

	// DLSS on Windows and Linux, FSR 4 and XeSS on Windows (sbbuild runtimes has their files)
	VendorFetch& vf = vendor_fetch();
	int gen;    // taken before the files are looked at: a download ending after that is shown at the next tick
	{
		std::lock_guard<std::mutex> l(vf.m);
		gen = vf.gen;
	}
#if defined(_WIN32) || (defined(__linux__) && defined(__x86_64__))
	vendor_row = true;
	const bool dlss = has_dlss(paths.repo);
#else
	const bool dlss = true;
#endif
#ifdef _WIN32
	const bool fsr4 = file_exists(paths.repo + "/amd_fidelityfx_loader_vk.dll") && file_exists(paths.repo + "/amd_fidelityfx_upscaler_vk.dll");
	const bool xess = file_exists(paths.repo + "/libxess.dll");
	std::string ready_s;
	for (const auto& h : {std::make_pair(dlss, "DLSS"), std::make_pair(fsr4, "FSR 4"), std::make_pair(xess, "XeSS")})
		if (h.first)
			ready_s += (ready_s.empty() ? "" : ", ") + std::string(h.second);
	ready_s = ready_s.empty() ? "Not downloaded" : ready_s + (dlss && fsr4 && xess ? ": all ready" : " ready, the rest not downloaded");
	const char* ready = ready_s.c_str();
#else
	const bool fsr4 = true, xess = true;
	const char* ready = dlss ? "DLSS is ready" : "Not downloaded";
#endif
	std::lock_guard<std::mutex> l(vf.m);
	vendor_seen = gen;
	get_dlss = !vf.busy && !dlss;
	get_fsr4 = !vf.busy && !fsr4;
	get_xess = !vf.busy && !xess;
	const bool failed = !vf.busy && !vf.said.empty() && (!dlss || !fsr4 || !xess);
	vendor_why = failed ? vf.said : "";        // the whole reason, in the tab note that wraps; the row's note is one line
	vendor_note = vf.busy ? "Downloading…" : failed ? "Not downloaded: the reason is on the left" : ready;
	for (const char* v : {"vendor_note", "vendor_why", "get_dlss", "get_fsr4", "get_xess", "vendor_row"})
		model.DirtyVariable(v);
}

// Get DLSS / Get FSR 4 / Get XeSS: the player accepted that vendor's licence (the Upscaling tab names it beside the button)
void App::get_runtimes(const char* vendor)
{
	std::vector<std::string> argv = build_command(paths.repo, "runtimes");
	VendorFetch& vf = vendor_fetch();
	{
		std::lock_guard<std::mutex> l(vf.m);
		if (vf.busy)
			return;
		vf.gen++;
		vf.said = argv.empty() ? NO_BUILD_TOOL : "";
		vf.busy = !argv.empty();
	}
	if (argv.empty())
	{
		refresh_settings();    // (after the lock: it takes it too)
		return;
	}
	argv.insert(argv.end(), {"--accept-licenses", vendor});
	std::thread([argv, repo = paths.repo] {
		int code = -1;
		std::string out = run_capture(argv, repo, &code);
		out.erase(out.find_last_not_of("\r\n") + 1);
		std::string last = out.substr(out.find_last_of('\n') + 1);    // npos + 1 = 0: the whole of a one-line answer
		if (last.rfind("runtimes: ", 0) == 0)
			last = last.substr(10);
		VendorFetch& f = vendor_fetch();
		std::lock_guard<std::mutex> l(f.m);
		f.busy = false;
		// (exit 0 with "left as it is": the player's own copy of another set stays, and the row says why nothing came)
		f.said = code ? (last.empty() ? "The download did not start" : last) : last.find("left as it is") != std::string::npos ? last : "";
		f.gen++;
	}).detach();
	refresh_settings();
	sound(0);
}

void App::set_tab(int t)
{
	tab = (t + 4) % 4;
	model.DirtyVariable("tab");
	refresh_settings();
	want_focus = true;
	sound(0);
}

void App::step_setting(int index, int dir)
{
	const auto& defs = setting_defs();
	if (index < 0 || index >= int(defs.size()))
		return;
	const SettingDef& d = defs[size_t(index)];
	if (setting_off(paths.config, d))
		return;
	write_setting(paths.config, d, d.options[size_t(next_option(d, read_setting(paths.config, d), dir))].first);
	if (index < 64)
		bump_count[index] = (std::abs(bump_count[index]) + 1) * (dir < 0 ? -1 : 1);
	refresh_settings(index);
	prompts_read();
	sound(0);
}

// ---------------------------------------------------------------------------------------------------- sounds
static std::vector<float> blip(float f1, float f2)
{
	const int rate = 48000, n = rate * (f2 > 0 ? 220 : 90) / 1000;
	std::vector<float> s(static_cast<size_t>(n));
	auto note = [](float f, float t) {
		return t <= 0 ? 0 : 0.12f * std::sin(6.2831853f * f * t) * std::exp(-t * 45) * std::min(1.f, t * 500);
	};
	for (int i = 0; i < n; i++)
		s[static_cast<size_t>(i)] = note(f1, float(i) / rate) + (f2 > 0 ? note(f2, float(i) / rate - 0.06f) : 0);
	return s;
}
void App::sound(int which)
{
	if (ini_get(paths.config + "/launcher.ini", "", "sounds", "on") != "on" || sound_failed)
		return;
	if (!sound_stream)
	{
		const SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, 48000};
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO) || !(sound_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr)))
		{
			sound_failed = true;
			return;
		}
		SDL_ResumeAudioStreamDevice(sound_stream);
	}
	static const std::vector<float> sounds[3] = {blip(1046.5f, 0), blip(784.f, 1046.5f), blip(1046.5f, 784.f)};
	const std::vector<float>& s = sounds[which];
	SDL_ClearAudioStream(sound_stream);
	SDL_PutAudioStreamData(sound_stream, s.data(), int(s.size() * sizeof(float)));
	SDL_FlushAudioStream(sound_stream);
}
void App::close_sound()
{
	if (!sound_stream)
		return;
	SDL_DestroyAudioStream(sound_stream);
	sound_stream = nullptr;
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void App::convert_textures()
{
	if (runner.running() || !built)
		return;
	ini_set(paths.config + "/graphics.ini", "", "bc7_textures", "on");
	build_error.clear();
	if (runner.start(paths.repo, {}, "textures"))
		job = Job::textures;
	else
		build_error = start_error(paths.repo);
	go("build");
}

void App::switch_textures()
{
	const std::string ini = paths.config + "/graphics.ini";
	ini_set(ini, "", "bc7_textures", ini_get(ini, "", "bc7_textures", "on") == "on" ? "off" : "on");
	refresh_settings();
}

void App::remove_textures()
{
	if (runner.running())
		return;
	ini_set(paths.config + "/graphics.ini", "", "bc7_textures", "off");
	std::error_code ec;
	std::filesystem::remove_all(paths.build + "/cache/bc7", ec);
	refresh_settings();
}

// ---------------------------------------------------------------------------------------------------- work
void App::browse()
{
	SDL_ShowOpenFolderDialog(
		[](void* user, const char* const* list, int) {
			App* app = static_cast<App*>(user);
			if (list && list[0])
			{
				std::lock_guard<std::mutex> lock(app->picked_mutex);
				app->picked_path = list[0];
				app->picked_kind = 1;
				app->picked = true;
			}
		},
		this, window, dump.empty() ? nullptr : dump.c_str(), false);
}

void App::browse_pkg()
{
	static const SDL_DialogFileFilter filters[] = {
		{"Switch Game (NUP / XCI / NSP)", "nup;xci;nsp"},
		{"All files", "*"},
	};
	SDL_ShowOpenFileDialog(
		[](void* user, const char* const* list, int) {
			App* app = static_cast<App*>(user);
			if (list && list[0])
			{
				std::lock_guard<std::mutex> lock(app->picked_mutex);
				app->picked_path = list[0];
				app->picked_kind = 1;
				app->picked = true;
			}
		},
		this, window, filters, 2, dump.empty() ? nullptr : dump.c_str(), false);
}

void App::browse_keys()
{
	static const SDL_DialogFileFilter filters[] = {
		{"Switch Keys (prod.keys)", "keys"},
		{"All files", "*"},
	};
	SDL_ShowOpenFileDialog(
		[](void* user, const char* const* list, int) {
			App* app = static_cast<App*>(user);
			if (list && list[0])
			{
				std::lock_guard<std::mutex> lock(app->picked_mutex);
				app->picked_path = list[0];
				app->picked_kind = 2;
				app->picked = true;
			}
		},
		this, window, filters, 2, keys_path.empty() ? nullptr : keys_path.c_str(), false);
}

void App::check_dump()
{
	if (runner.running() || dump.empty())
	{
		if (dump.empty())
		{
			checks = {{"Choose your dump folder or .nup / .xci / .nsp file first", "", "fail"}};
			model.DirtyVariable("checks");
		}
		return;
	}
	update_dump_kind();
	verified = false;
	checks = {{"Checking your dump", "WORKING", "run"}};
	std::vector<std::string> args = {"--dump", dump, "--only", "verify"};
	if (dump_needs_keys && !keys_path.empty())
	{
		args.push_back("--keys");
		args.push_back(keys_path);
	}
	if (accept_modified)
		args.push_back("--accept-modified");
	if (runner.start(paths.repo, args))
	{
		job = Job::verify;
		checking = true;
	}
	else
		checks = {{start_error(paths.repo), "", "fail"}};
	for (const char* v : {"checks", "checking", "verified"})
		model.DirtyVariable(v);
}

void App::start_build()
{
	if (runner.running())
		return;
	update_dump_kind();
	std::vector<std::string> args;
	if (!dump.empty())
		args = {"--dump", dump};
	if (dump_needs_keys && !keys_path.empty())
	{
		args.push_back("--keys");
		args.push_back(keys_path);
	}
	if (move_dump && !dump_is_pkg)
		args.push_back("--move-dump");
	if (accept_modified)
		args.push_back("--accept-modified");
	build_error.clear();
	mods_rebuild = false;
	if (runner.start(paths.repo, args))
		job = Job::build;
	else
		build_error = start_error(paths.repo);
	go("build");
}

void App::tick()
{
	if (screen == "settings")
	{
		int gen;
		{
			std::lock_guard<std::mutex> l(vendor_fetch().m);
			gen = vendor_fetch().gen;
		}
		if (gen != vendor_seen)
			refresh_settings();
	}
	if (leaving && system->GetElapsedTime() - leave_at >= 0.20)
		go_now(next_screen);
	{
		std::lock_guard<std::mutex> lock(picked_mutex);
		if (picked)
		{
			picked = false;
			if (picked_kind == 2)
			{
				keys_path = picked_path;
				verified = false;
				for (const char* v : {"keys_path", "verified"})
					model.DirtyVariable(v);
			}
			else
			{
				dump = picked_path;
				verified = false;
				dump_modified = accept_modified = false;
				update_dump_kind();
				for (const char* v : {"dump", "verified", "dump_modified", "accept_modified"})
					model.DirtyVariable(v);
			}
		}
	}
	{
		std::string tag, message;
		const update::State us = update::state(tag, message);
		const int seen = int(us == update::State::checking ? update::State::none : us);
		if (us == update::State::done)
			running = false;
		else if (seen != update_seen || message != update_message)
		{
			update_seen = seen;
			update_message = message;
			refresh_title();
		}
	}
	if (!runner.poll() && !((job == Job::build || job == Job::textures) && runner.running()))
		return;
	if (job == Job::verify)
	{
		checks.clear();
		bool modified = false;
		for (const std::string& l : runner.lines)
		{
			std::string t = l.substr(std::min(l.size(), l.find_first_not_of(' ')));
			modified |= t.find("--accept-modified") != std::string::npos || t.rfind("warning:", 0) == 0;
			if (t.find("--accept-modified") != std::string::npos)
				t = "The dump differs from the supported version. Turn on \"Use a modified dump\" to build anyway.";
			if (!t.empty() && t.rfind("setup:", 0) != 0 && t.rfind("Start the game:", 0) != 0)
				checks.push_back({t, "", "done"});
		}
		if (modified && !dump_modified)
		{
			dump_modified = true;
			model.DirtyVariable("dump_modified");
		}
		if (runner.running())
			checks = {{"Checking your dump", upper_str(phase_of(runner.current.empty() ? "deps" : runner.current)), "run"}};
		else
		{
			checking = false;
			verified = std::find(runner.done.begin(), runner.done.end(), "verify") != runner.done.end();
			CheckRow why = checks.empty() ? CheckRow{"The dump did not pass the checks", "FAILED", "fail"} : checks.back();
			why.state = "fail";
			if (why.right.empty()) why.right = "FAILED";
			checks = verified
				? std::vector<CheckRow>{
					{"Found exefs and romfs", "OK", "done"},
					{"The supported version", "OK", "done"},
					{"Ready to build", "ABOUT 5 GB", "done"}}
				: std::vector<CheckRow>{why};
			job = Job::none;
		}
		for (const char* v : {"checks", "checking", "verified"})
			model.DirtyVariable(v);
		return;
	}
	if ((job == Job::build || job == Job::textures) && !runner.running())
	{
		const bool built_game = job == Job::build;
		job = Job::none;
		if (runner.exit_code && !play_after_stop)
		{
			build_error.clear();
			bool after = false;
			for (const std::string& l : runner.lines)
			{
				if (after && build_error.size() < 600)
					build_error += (build_error.empty() ? "" : " ") + l.substr(std::min(l.size(), l.find_first_not_of(' ')));
				after |= l.find("FAILED") != std::string::npos;
			}
			for (const std::string& l : runner.lines)
				if (const size_t at = l.find("sbbuild: "); build_error.empty() && at != std::string::npos)
					build_error = l.substr(at + 9);
			if (build_error.empty())
				build_error = !built_game ? "The texture conversion was stopped."
					: runner.failed.empty() ? "The build was stopped." : "The " + runner.failed + " step failed; see build/logs.";
		}
		else if (built_game)
			std::ofstream(paths.build + "/" BUILT_VERSION, std::ios::binary) << SB_VERSION;
		else
			for (const std::string& l : runner.lines)
				if (const size_t at = l.find("warning: "); at != std::string::npos)
					build_error = l.substr(at + 9);
		refresh_title();
		if (screen == "build")
			want_focus = true;
		if (play_after_stop)
		{
			play_after_stop = false;
			want_play = true;
		}
	}
	refresh_build();
}

// also after a start that stopped part way (fail, ~App): each piece only if init got that far
void App::release_window()
{
	if (window)
		SDL_StopTextInput(window);
	ctx = nullptr;
	if (rml_inited)
	{
		Rml::Shutdown();
		rml_inited = false;
	}
	if (render)
	{
		render->Shutdown();
		render.reset();
	}
	if (system)
	{
		Rml::SetSystemInterface(nullptr);
		system.reset();
	}
	if (gpu)
	{
		if (gpu_claimed && window)
			SDL_ReleaseWindowFromGPUDevice(gpu, window);
		gpu_claimed = false;
		SDL_DestroyGPUDevice(gpu);
		gpu = nullptr;
	}
	for (SDL_Gamepad* p : pads)
		SDL_CloseGamepad(p);
	pads.clear();
}

void App::play()
{
	if (runner.running() && job != Job::textures)
	{
		go(job == Job::verify ? "setup" : "build");
		return;
	}
	if (runner.running() && !stale)
	{
		play_after_stop = true;
		runner.stop();
		return;
	}
	std::string tag, message;
	if (play_only && !after_switch && !update_offered && update::state(tag, message) == update::State::available)
	{
		update_offered = true;
		return;
	}
	if (stale)
	{
		play_only = false;
		go("build");
		build_error = "This copy was built by an older version. Press Rebuild to update it.";
		model.DirtyVariable("build_error");
		return;
	}
	GameStart g = prepare_game(paths, program, after_switch);
	if (!g.error.empty() && program)
	{
		program_switch_drop(paths);
		program = 0;
	}
	if (!g.error.empty())
	{
		play_only = false;
		go_now("title");
		status_bad = true;
		status_title = "NOT READY";
		status_line = g.error;
		update_title_right();
		for (const char* v : {"status_bad", "status_title", "status_line"})
			model.DirtyVariable(v);
		return;
	}
	close_sound();
	if (g.in_process)
	{
		release_window();
		close_log();
		run_in_process(g, paths, window, !play_only);
	}
	returned_code = run_child(paths, window, program);
	program = 0, after_switch = false;
	if (returned_code == PROGRAM_SWITCH_EXIT && (program = program_switch_target(paths)) >= 0)
	{
		after_switch = want_play = true;
		return;
	}
	program = 0;
	if (play_only)
		running = false;
	refresh_title();
}

// ---------------------------------------------------------------------------------------------------- --prepare
namespace {
volatile std::sig_atomic_t g_prepare_stop = 0;   // RecompLauncher's Cancel: the build stops, and resumes at the next run
}

// RecompLauncher's setup step (recomplauncher.json, prepare): the Build screen's build with no window. The arguments after
// --prepare go to sbbuild setup as they are; its steps come out as "progress <0..1> <what>" lines, by the screen's weights.
// A finished build is marked as this release's and its textures converted, as start_build() and tick() do
int prepare_main(int argc, char** argv)
{
	const Paths paths = Paths::find(argc, argv);
#ifndef _WIN32
	std::signal(SIGTERM, [](int) { g_prepare_stop = 1; });
	std::signal(SIGINT, [](int) { g_prepare_stop = 1; });
#endif
	BuildRunner runner;
	std::string said;
	double said_at = -1e9;
	// at most a line a second, and one a minute at least: a step silent for an hour counts as stuck
	auto say = [&](float f, std::string what, bool now = false) {
		char l[512];
		std::snprintf(l, sizeof l, "progress %.3f %s", std::clamp(f, 0.f, 1.f), what.c_str());
		const double t = now_seconds();
		if (now || (l != said && t - said_at >= 1) || t - said_at >= 60)
		{
			std::printf("%s\n", l);
			std::fflush(stdout);
			said = l, said_at = t;
		}
	};
	auto follow = [&](const std::function<void()>& show) {
		while (runner.running())
		{
			if (g_prepare_stop)
				runner.stop();
			if (!runner.poll())
				SDL_Delay(200);
			show();
		}
	};
	auto output = [&] {
		for (const std::string& l : runner.lines)
			std::printf("%s\n", l.c_str());
		std::fflush(stdout);
	};
	std::vector<std::string> setup_args;           // all but --data (Paths::find's), which sbbuild does not take
	for (int i = 2; i < argc; i++)
		if (!std::strcmp(argv[i], "--data"))
			i++;
		else if (std::strncmp(argv[i], "--data=", 7))
			setup_args.push_back(argv[i]);
	if (!runner.start(paths.repo, setup_args))
	{
		std::printf("%s\n", start_error(paths.repo));
		return 1;
	}
	say(0, "Starting the build", true);
	follow([&] {
		const int cur = step_index(runner.current);
		if (cur < 0)
			return;
		float f = 0;
		for (const std::string& s : BuildRunner::steps())
			if (step_index(s) < cur)
				f += weight(s);
		std::string what = phase_of(runner.current);
		what[0] = char(std::toupper(static_cast<unsigned char>(what[0])));
		if ((runner.current == "compile" || runner.current == "convert") && runner.to_compile > 0)
		{
			f += weight(runner.current) * float(runner.compiled) / float(runner.to_compile);
			what += " " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " files";
		}
		say(f * .85f, what);
	});
	if (runner.exit_code || g_prepare_stop)
	{
		output();                                // sbbuild's reason, after its FAILED line
		return runner.exit_code ? runner.exit_code : 1;
	}
	for (const std::string& l : runner.runtimes)     // the licence ticks' downloads: a failed one is only a warning, so say it here
		std::printf("%s\n", l.c_str());
	std::fflush(stdout);
	std::ofstream(paths.build + "/" BUILT_VERSION, std::ios::binary) << SB_VERSION;
#ifndef __APPLE__                                // Apple's GPUs read the game's ASTC textures as they are
	std::error_code ec;
	if (TEXTURES && ini_get(paths.config + "/graphics.ini", "", "bc7_textures", "on") == "on" && !file_exists(paths.build + "/cache/bc7/complete") &&
		double(std::filesystem::space(paths.build, ec).available) + folder_bytes(paths.build + "/cache/bc7") >= TEX_NEED &&
		runner.start(paths.repo, {}, "textures"))
	{
		say(.85f, "Converting textures", true);
		follow([&] {
			const float f = runner.to_compile > 0 ? float(runner.compiled) / float(runner.to_compile) : 0;
			say(.85f + .15f * f, "Converting textures, archive " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile));
		});
		if (g_prepare_stop)
			return 1;
		if (runner.exit_code)                    // optional: the game decodes the rest as it plays, and Settings goes on with them
			output();
	}
#endif
	say(1, "Ready to play", true);
	return 0;
}
