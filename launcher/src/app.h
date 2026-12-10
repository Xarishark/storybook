// The launcher: one SDL window, RmlUi screens on SDL's GPU API (ui/launcher.rml), the build (BuildRunner) and the start
// of the game (game_host). Screens: title menu, your dump (setup), building, mods, settings.
#pragma once
#include "build_runner.h"
#include "config.h"
#include "RmlUi_Platform_SDL.h"
#include "ui_render.h"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

/* test aid: LAUNCHER_SLOWMO=<n> slows every animation n times (RmlUi's clock), so frames of a 0.3 s motion can be grabbed */
struct SlowSystem : SystemInterface_SDL
{
	double slow = 1;
	std::FILE* log_file = nullptr;     // launcher.log: RmlUi's warnings and errors go there too
	std::string last_error;
	explicit SlowSystem(SDL_Window* w, std::FILE* log = nullptr) : SystemInterface_SDL(w), log_file(log)
	{
		if (const char* e = std::getenv("LAUNCHER_SLOWMO"))
			slow = std::max(1.0, std::atof(e));
	}
	double GetElapsedTime() override { return SystemInterface_SDL::GetElapsedTime() / slow; }
	bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
	{
		if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT || type == Rml::Log::LT_WARNING)
		{
			if (log_file)
			{
				std::fprintf(log_file, "rmlui [%s]: %s\n", type == Rml::Log::LT_WARNING ? "warn" : "error", message.c_str());
				std::fflush(log_file);
			}
			if (type != Rml::Log::LT_WARNING)
				last_error = message;
		}
		return SystemInterface_SDL::LogMessage(type, message);
	}
	void JoinPath(Rml::String& out, const Rml::String& document, const Rml::String& path) override
	{
		const size_t q = path.find('?');
		SystemInterface_SDL::JoinPath(out, document, path.substr(0, q));
		if (q != Rml::String::npos)
			out += path.substr(q);
	}
};

struct CheckRow { Rml::String text, right, state; };
struct StepRow { Rml::String num, name, note, right, state; };
struct ModRow { Rml::String name, note, kind; bool on = true; };
struct SettingRow { Rml::String name, note, value; int index = 0; Rml::String bump = "none"; bool off = false; };
struct MenuRow { Rml::String label, tag; std::string action; bool dim = false; };
struct InfoRow { Rml::String label, value; bool lit = false; };

class App {
public:
	~App();
	bool init(int argc, char** argv);
	int run();

private:
	Paths paths;
	std::FILE* log_file = nullptr;     // <logs>/launcher.log: this start's versions, drivers and why it stopped
	std::string log_path;
	bool gpu_claimed = false, rml_inited = false;   // how far init got: release_window undoes only that much
	bool draw_err_logged = false;      // a failing frame is logged once, not every refresh
	SDL_Window* window = nullptr;
	SDL_GPUDevice* gpu = nullptr;
	std::unique_ptr<UiRender> render;
	std::unique_ptr<SlowSystem> system;
	TextInputMethodEditor_SDL ime;
	Rml::Context* ctx = nullptr;
	Rml::DataModelHandle model;
	std::vector<SDL_Gamepad*> pads;
	Rml::Input::KeyIdentifier last_nav_key = Rml::Input::KI_UNKNOWN;      // a mirrored press from a second source (Steam Input) is dropped
	Uint64 last_nav_ms = 0;
	SDL_JoystickID last_nav_pad = 0;
	bool last_nav_from_pad = false;
	int prompts = 4;                // footer hints: 1 Switch, 2 PlayStation, 3 Xbox, 4 keyboard
	bool prompts_fixed = false;     // [general] button_prompts names one; else they follow what was used last
	void prompts_read();
	void prompts_use(int family);
	void prompts_use(SDL_Gamepad* pad);
	std::vector<std::vector<Rml::byte>> font_data;

	// what the screens show (the data model "sb")
	Rml::String screen = "title";
	bool built = false, status_bad = false;
	Rml::String status_title, status_line, footer_info, version;
	std::vector<MenuRow> menu;
	int title_focus = 0;            // highlighted item on the title menu (drives the right-page summary)
	Rml::String right_kick, right_title, right_desc;
	std::vector<InfoRow> right_rows;
	Rml::String when_built_str;
	int mods_on_count = 0;
	Rml::String update_tag;
	bool stale = false;
	Rml::String dump, keys_path;
	bool dump_is_pkg = false;
	bool dump_needs_keys = false;   // an .xci / .nsp; a .nup needs none
	bool checking = false, verified = false;
	bool move_dump = false;
	bool dump_modified = false;
	bool accept_modified = false;
	std::vector<CheckRow> checks;
	bool building = false, converting = false;
	float progress = 0;
	int percent = 0;
	Rml::String phase, phase_upper, build_aside, build_line, build_error, forest_src = "gen:pb_forest?p=0";
	bool show_log = false;
	std::vector<StepRow> steps;
	std::vector<Rml::String> log;
	std::vector<ModRow> mods;
	std::vector<ModEntry> mod_entries;
	Rml::String mods_summary, mods_error;
	bool mods_rebuild = false;
	std::vector<SettingRow> settings;
	int tab = 0;
	int row_count = 0;
	bool leaving = false;
	Rml::String next_screen; double leave_at = 0;
	int bump_count[64] = {};
	Rml::String app_name = APP_NAME;
	Rml::String tex_note, tex_action, tex_switch;
	bool tex_remove = false;
	Rml::String shortcut_note = "Starts the game without the launcher";
	Rml::String vendor_note;               // settings, Upscaling: the vendors' upscaler files (sbbuild runtimes), or the download's state
	Rml::String vendor_why;                // why the last download failed, whole
	bool get_dlss = false, get_fsr4 = false, get_xess = false, vendor_row = false;   // their Get buttons; vendor_row: this system uses one of them
	int vendor_seen = 0;                   // the download's state as the row last showed it

	// work for the main loop
	BuildRunner runner;
	enum class Job { none, verify, build, textures } job = Job::none;
	bool running = true, want_play = false, want_focus = true;
	int program = 0;
	bool after_switch = false;
	bool play_only = false;
	bool update_offered = false;
	bool play_after_stop = false;
	bool typed = false;
	int returned_code = -1;
	std::mutex picked_mutex;
	std::string picked_path;
	int picked_kind = 0;            // 1 = dump folder/file, 2 = prod.keys
	bool picked = false;
	SDL_AudioStream* sound_stream = nullptr;
	bool sound_failed = false;
	Rml::Element* last_focus = nullptr;
	int update_seen = 0;
	Rml::String update_message;
	int frames_drawn = 0;           // for LAUNCHER_SHOT test capture

	void open_log();
	void close_log();
	void log_line(const char* fmt, ...);
	void fail(const std::string& message);
	bool create_window();
	bool create_ui();
	void bind_model();
	void handle(SDL_Event& ev);
	bool key(Rml::Input::KeyIdentifier k);
	void hover_focus();
	bool hint_click(float x);
	void back();
	void tick();
	void draw();
	void rescale();
	void focus_first();
	void update_title_right();
	void update_dump_kind();

	void go(const Rml::String& to);
	void go_now(const Rml::String& to);
	void refresh_title();
	void refresh_build();
	void refresh_mods();
	void refresh_settings(int bumped = -1);
	void set_tab(int t);
	void step_setting(int index, int dir);
	void convert_textures();
	void remove_textures();
	void switch_textures();
	void get_runtimes(const char* vendor);
	void toggle_mod(int index);
	void check_dump();
	void start_build();
	void browse();
	void browse_pkg();
	void browse_keys();
	void play();
	void release_window();
	void sound(int which);
	void close_sound();
};

// storybook-launcher --prepare <sbbuild setup's arguments>: the build without a window, for RecompLauncher's setup step (app.cpp)
int prepare_main(int argc, char** argv);
