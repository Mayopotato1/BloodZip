#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace bz {
namespace fs = std::filesystem;

enum class Action { Pack, PackOptions, ExtractOptions, ExtractHere, ExtractFolder };

struct Request {
    Action action;
    std::vector<fs::path> inputs;
};

struct Job {
    Request request;
    fs::path destination;
    int level = 3;
    int threads = 0;
};

struct Failure { std::wstring message; };
struct Cancelled {};

using Progress = std::function<void(std::wstring, std::wstring)>;
struct Transfer {
    bool known = false;
    bool final = false;
    bool planning = false;
    uint64_t total = 0, bytes = 0, files = 0, completed = 0, speed = 0, skipped = 0;
    std::wstring current;
};
using Telemetry = std::function<void(Transfer)>;
enum class ConflictChoice { Replace, Skip, Cancel };
using Conflict = std::function<ConflictChoice(const fs::path&, bool)>;

const wchar_t* action_name(Action action);
bool parse_action(const std::wstring& value, Action& action);
bool packs(Action action);
fs::path default_zip(const Request& request);
std::wstring utf8_text(const std::string& input);
void perform(const Job& job, const std::atomic_bool& cancelled, const Progress& progress,
             const Conflict& conflict, const Telemetry& telemetry = {});

int desktop(HINSTANCE instance, Request request);
bool pick_files(Request& request);
int shell_server(Action action, Request& request);
}
