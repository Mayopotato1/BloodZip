#include "explorer.h"
#include <objbase.h>
#include <algorithm>
#include <charconv>
#include <optional>
#include <string_view>
#include <memory>
#include <stdexcept>
#include <system_error>

namespace bz {

const wchar_t* action_name(Action action) {
    switch (action) {
    case Action::Pack: return L"pack";
    case Action::PackOptions: return L"pack-options";
    case Action::ExtractOptions: return L"extract-options";
    case Action::ExtractHere: return L"extract-here";
    case Action::ExtractFolder: return L"extract-folder";
    }
    return L"";
}

bool parse_action(const std::wstring& value, Action& action) {
    for (auto candidate : {Action::Pack, Action::PackOptions, Action::ExtractOptions,
                           Action::ExtractHere, Action::ExtractFolder}) {
        if (value == action_name(candidate)) { action = candidate; return true; }
    }
    return false;
}

bool packs(Action action) { return action == Action::Pack || action == Action::PackOptions; }

std::wstring utf8_text(const std::string& input) {
    if (input.empty()) return {};
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int size = MultiByteToWideChar(cp, flags, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (!size) {
        cp = CP_ACP;
        flags = 0;
        size = MultiByteToWideChar(cp, flags, input.data(), static_cast<int>(input.size()), nullptr, 0);
    }
    std::wstring output(size, L'\0');
    if (size) MultiByteToWideChar(cp, flags, input.data(), static_cast<int>(input.size()), output.data(), size);
    return output;
}

static std::wstring system_message(DWORD error) {
    wchar_t* ptr = nullptr;
    DWORD count = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, reinterpret_cast<wchar_t*>(&ptr), 0, nullptr);
    std::wstring result = count ? std::wstring(ptr, count) : L"Windows error " + std::to_wstring(error);
    LocalFree(ptr);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) result.pop_back();
    return result;
}

[[noreturn]] static void io_error(const std::wstring& message, DWORD error = GetLastError()) {
    throw Failure{message + L"\n" + system_message(error)};
}

static void poll(const std::atomic_bool& cancel) {
    if (cancel.load()) throw Cancelled{};
}

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE handle) : value(handle) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

static bool equal_path(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

static DWORD destination_attributes(const fs::path& path) {
    DWORD flags = GetFileAttributesW(path.c_str());
    if (flags != INVALID_FILE_ATTRIBUTES) return flags;
    auto error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
        io_error(L"Cannot inspect the destination:\n" + path.wstring(), error);
    return INVALID_FILE_ATTRIBUTES;
}

static void require_new(const fs::path& path) {
    if (destination_attributes(path) != INVALID_FILE_ATTRIBUTES)
        throw Failure{L"An item already exists at:\n" + path.wstring()};
}

static DWORD input_attributes(const fs::path& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) io_error(L"Cannot read:\n" + path.wstring());
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        throw Failure{L"Links, junctions, and other reparse points are not supported:\n" + path.wstring()};
    return attributes;
}

static fs::path module_directory() {
    std::wstring name(32768, L'\0');
    DWORD got = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!got || got == name.size()) io_error(L"Cannot locate BloodZip Explorer.");
    name.resize(got);
    return fs::path(name).parent_path();
}

static fs::path absolute_normal(const fs::path& name) {
    DWORD needed = GetFullPathNameW(name.c_str(), 0, nullptr, nullptr);
    if (!needed) io_error(L"Invalid path:\n" + name.wstring());
    std::wstring result(needed, L'\0');
    DWORD got = GetFullPathNameW(name.c_str(), needed, result.data(), nullptr);
    if (!got || got >= needed) io_error(L"Invalid path:\n" + name.wstring());
    result.resize(got);
    return fs::path(result);
}

fs::path default_zip(const Request& request) {
    const auto& first = request.inputs.front();
    if (request.inputs.size() != 1) return first.parent_path() / L"BloodZip archive.zip";
    auto name = (GetFileAttributesW(first.c_str()) & FILE_ATTRIBUTE_DIRECTORY) ?
        first.filename() : first.stem();
    if (name.empty()) name = L"BloodZip archive";
    auto result = first.parent_path() / (name.wstring() + L".zip");
    if (equal_path(first, result)) result = first.parent_path() / (first.filename().wstring() + L".zip");
    return result;
}

struct Stage {
    fs::path path;
    explicit Stage(const fs::path& parent) {
        GUID id{};
        if (FAILED(CoCreateGuid(&id))) throw Failure{L"Cannot create a temporary workspace."};
        wchar_t name[40]{};
        StringFromGUID2(id, name, ARRAYSIZE(name));
        path = parent / (L".bloodzip-explorer-" + std::wstring(name));
        if (!CreateDirectoryW(path.c_str(), nullptr)) io_error(L"Cannot create a temporary workspace in:\n" + parent.wstring());
    }
    ~Stage() { if (!path.empty()) { std::error_code error; fs::remove_all(path, error); } }
    Stage(const Stage&) = delete;
};

static DWORD CALLBACK copying(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
    DWORD, DWORD, HANDLE, HANDLE, LPVOID context) {
    return static_cast<const std::atomic_bool*>(context)->load() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

static void stage_input(const fs::path& source, const fs::path& target,
                        const fs::path& stage, const std::atomic_bool& cancel, unsigned depth = 0) {
    poll(cancel);
    if (depth > 256 || equal_path(source, stage))
        throw Failure{L"The selected folder contains the temporary workspace or is too deeply nested."};
    DWORD attributes = input_attributes(source);
    require_new(target);
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
        if (!CreateDirectoryW(target.c_str(), nullptr)) io_error(L"Cannot stage folder:\n" + source.wstring());
        for (const auto& entry : fs::directory_iterator(source))
            stage_input(entry.path(), target / entry.path().filename(), stage, cancel, depth + 1);
    } else {
        if (!CopyFileExW(source.c_str(), target.c_str(), copying, const_cast<std::atomic_bool*>(&cancel),
                         nullptr, COPY_FILE_FAIL_IF_EXISTS)) {
            DWORD error = GetLastError();
            poll(cancel);
            io_error(L"Cannot stage file:\n" + source.wstring(), error);
        }
        // Make the disposable copy deletable even if the source was read-only.
        DWORD copy_flags = GetFileAttributesW(target.c_str());
        if (copy_flags != INVALID_FILE_ATTRIBUTES && (copy_flags & FILE_ATTRIBUTE_READONLY))
            if (!SetFileAttributesW(target.c_str(), copy_flags & ~FILE_ATTRIBUTE_READONLY))
                io_error(L"Cannot prepare the temporary file for cleanup.");
    }
}

// Quote for Windows argv, including backslashes immediately before quotes or the closing quote.
static std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result += c;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

static BOOL WINAPI own_console_handler(DWORD event) {
    return event == CTRL_BREAK_EVENT || event == CTRL_C_EVENT;
}

static bool parse_number(std::string_view value, uint64_t& result) {
    auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool parse_transfer(std::string_view line, Transfer& result) {
    if (!line.starts_with("BZP1\t")) return false;
    line.remove_prefix(5);
    std::string_view fields[9];
    for (auto& field : fields) {
        auto end = line.find('\t');
        if (end == line.npos) return false;
        field = line.substr(0, end);
        line.remove_prefix(end + 1);
    }
    uint64_t mode = 0, known = 0;
    if (!parse_number(fields[0], mode) || mode > 2 || !parse_number(fields[1], known) || known > 1 ||
        !parse_number(fields[2], result.total) || !parse_number(fields[3], result.bytes) ||
        !parse_number(fields[4], result.files) || !parse_number(fields[5], result.completed) ||
        !parse_number(fields[6], result.speed) || line.size() % 2) return false;
    result.final = mode == 1;
    result.planning = mode == 2;
    result.known = known != 0;
    std::string name;
    name.reserve(line.size() / 2);
    for (size_t i = 0; i < line.size(); i += 2) {
        int a = hex_digit(line[i]), b = hex_digit(line[i + 1]);
        if (a < 0 || b < 0) return false;
        name += static_cast<char>(16 * a + b);
    }
    result.current = utf8_text(name);
    return true;
}

struct EngineOutput {
    const Telemetry& telemetry;
    std::string pending, diagnostics;
    Transfer transfer;

    void drain(HANDLE pipe) {
        DWORD available = 0;
        while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available) {
            char buffer[4096];
            DWORD read = 0;
            if (!ReadFile(pipe, buffer, std::min<DWORD>(available, sizeof(buffer)), &read, nullptr) || !read) break;
            pending.append(buffer, read);
            size_t start = 0;
            for (size_t end; (end = pending.find('\n', start)) != std::string::npos; start = end + 1) {
                std::string_view line(pending.data() + start, end - start);
                if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                Transfer packet;
                if (parse_transfer(line, packet)) {
                    transfer = std::move(packet);
                    if (telemetry) telemetry(transfer);
                } else {
                    diagnostics.append(line);
                    diagnostics += '\n';
                    if (diagnostics.size() > 8192) diagnostics.erase(0, diagnostics.size() - 8192);
                }
            }
            pending.erase(0, start);
            if (pending.size() > 16384) pending.erase(0, pending.size() - 16384);
        }
    }
};


static Transfer run_engine(const std::vector<std::wstring>& args, const std::atomic_bool& cancel,
                           bool plan, const Telemetry& telemetry) {
    poll(cancel);
    auto engine = module_directory() / L"bloodzip.exe";
    if (GetFileAttributesW(engine.c_str()) == INVALID_FILE_ATTRIBUTES)
        throw Failure{L"bloodzip.exe is missing. Keep it next to BloodZip-Explorer.exe."};
    std::wstring line = quote(engine.wstring());
    for (const auto& arg : args) line += L" " + quote(arg);
    line += plan ? L" --progress-plan" : L" --progress";
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    Handle reader, output;
    if (!CreatePipe(&reader.value, &output.value, &inherit, 0) ||
        !SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0)) io_error(L"Cannot capture BloodZip output.");
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                             OPEN_EXISTING, 0, nullptr));
    if (input.value == INVALID_HANDLE_VALUE) io_error(L"Cannot open the system null device.");
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = input.value;
    startup.hStdOutput = startup.hStdError = output.value;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(engine.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NEW_CONSOLE,
                        nullptr, nullptr, &startup, &process)) io_error(L"Cannot start BloodZip.");
    Handle child(process.hProcess), thread(process.hThread);
    CloseHandle(output.value);
    output.value = nullptr;
    bool attached = false, sent = false;
    auto detach = std::unique_ptr<void, decltype([](void*) { FreeConsole(); })>{};
    EngineOutput engine_output{telemetry};
    while (WaitForSingleObject(child.value, 50) == WAIT_TIMEOUT) {
        engine_output.drain(reader.value);
        if (cancel.load() && !sent) {
            if (!attached && AttachConsole(process.dwProcessId)) {
                attached = true;
                detach.reset(reinterpret_cast<void*>(1));
                if (!SetConsoleCtrlHandler(own_console_handler, TRUE)) {
                    detach.reset();
                    attached = false;
                }
            }
            if (attached && GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0)) sent = true;
        }
    }
    engine_output.drain(reader.value);
    DWORD code = 1;
    if (!GetExitCodeProcess(child.value, &code)) io_error(L"Cannot read the BloodZip exit status.");
    if (code == 130 || (cancel.load() && sent && code == 0xc000013a)) throw Cancelled{};
    if (code != 0) {
        std::wstring detail = utf8_text(engine_output.diagnostics + engine_output.pending);
        if (detail.empty()) detail = L"Exit code " + std::to_wstring(code);
        throw Failure{L"BloodZip could not finish the operation.\n" + detail};
    }
    if (plan ? !engine_output.transfer.planning : !engine_output.transfer.final)
        throw Failure{L"The engine did not report completion. Use the bloodzip.exe included in this bundle."};
    return engine_output.transfer;
}

static std::wstring codec_for(const fs::path& archive) {
    auto ext = archive.extension();
    if (equal_path(ext, L".zip")) return L"zip";
    if (equal_path(ext, L".zst") || equal_path(ext, L".zstd")) return L"zstd";
    if (equal_path(ext, L".lz4")) return L"lz4";
    throw Failure{L"Unsupported archive extension:\n" + archive.wstring()};
}

struct Meter {
    const Telemetry& draw;
    std::optional<Transfer> plan;
    Transfer last;
    uint64_t prior_bytes = 0, prior_files = 0, skipped_bytes = 0, skipped_files = 0;

    static uint64_t without(uint64_t total, uint64_t skipped) { return total - std::min(total, skipped); }

    void show() const {
        if (!draw) return;
        Transfer visible = last;
        visible.bytes = without(visible.bytes, skipped_bytes);
        visible.total = without(visible.total, skipped_bytes);
        visible.files = without(visible.files, skipped_files);
        visible.completed = without(visible.completed, skipped_files);
        visible.skipped = skipped_files;
        draw(std::move(visible));
    }

    void observe(Transfer sample) {
        sample.bytes += prior_bytes;
        sample.completed += prior_files;
        if (plan) {
            sample.files = plan->files;
            sample.final = sample.final && sample.completed == sample.files;
            sample.known = plan->known;
            sample.total = plan->total;
            if (!sample.known && sample.final) {
                sample.known = true;
                sample.total = sample.bytes;
            }
        }
        last = std::move(sample);
        show();
    }

    Transfer run(const std::vector<std::wstring>& args, const std::atomic_bool& cancel,
                 const std::function<void()>& started) {
        last.speed = 0;
        if (prior_files) show();
        bool preparing = true;
        auto result = run_engine(args, cancel, false, [&](Transfer value) {
            if (preparing) {
                started();
                preparing = false;
            }
            observe(std::move(value));
        });
        prior_bytes += result.bytes;
        prior_files += result.completed;
        last.speed = 0;
        show();
        return result;
    }

    void skip(const fs::path& path, const std::atomic_bool& cancel) {
        const auto count_file = [&](const fs::path& file) {
            skipped_bytes += fs::file_size(file);
            ++skipped_files;
        };
        poll(cancel);
        if (input_attributes(path) & FILE_ATTRIBUTE_DIRECTORY) {
            for (const auto& entry : fs::recursive_directory_iterator(path)) {
                poll(cancel);
                if (!(input_attributes(entry.path()) & FILE_ATTRIBUTE_DIRECTORY)) count_file(entry.path());
            }
        } else count_file(path);
        show();
    }
};


static void unpack(const fs::path& archive, const std::wstring& codec, const fs::path& output,
                   const std::atomic_bool& cancel, Meter& meter, const std::function<void()>& started) {
    meter.run({L"unpack", codec, archive.wstring(), output.wstring(), L"--mode", L"cpu"}, cancel, started);
}

struct Publication {
    const std::vector<fs::path>& inputs;
    const std::atomic_bool& cancel;
    const Conflict& conflict;
    Meter meter;
    size_t published = 0;
};

static void publish_item(const fs::path& from, const fs::path& to, Publication& state);

static void publish_contents(const fs::path& from, const fs::path& to, Publication& state) {
    std::vector<fs::path> members;
    for (const auto& entry : fs::directory_iterator(from)) {
        poll(state.cancel);
        members.push_back(entry.path());
    }
    for (const auto& member : members) publish_item(member, to / member.filename(), state);
}

static void publish_item(const fs::path& from, const fs::path& to, Publication& state) {
    poll(state.cancel);
    DWORD source = input_attributes(from);
    DWORD dest = destination_attributes(to);
    DWORD flags = MOVEFILE_WRITE_THROUGH;
    if (dest != INVALID_FILE_ATTRIBUTES) {
        bool existing_directory = (dest & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool source_directory = (source & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool link = (dest & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (!link && existing_directory && source_directory) {
            publish_contents(from, to, state);
            return;
        }
        bool protected_input = std::any_of(state.inputs.begin(), state.inputs.end(),
            [&](const fs::path& path) { return equal_path(path, to); });
        bool can_replace = !link && !existing_directory && !source_directory && !protected_input;
        auto choice = state.conflict(to, can_replace);
        if (choice == ConflictChoice::Skip) { state.meter.skip(from, state.cancel); return; }
        if (choice == ConflictChoice::Cancel) throw Cancelled{};
        if (!can_replace) throw Failure{L"This item cannot be replaced:\n" + to.wstring()};
        DWORD current = destination_attributes(to);
        if (current != INVALID_FILE_ATTRIBUTES &&
            (current & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw Failure{L"The destination changed while the prompt was open:\n" + to.wstring()};
        flags |= MOVEFILE_REPLACE_EXISTING;
    }
    poll(state.cancel);
    if (!MoveFileExW(from.c_str(), to.c_str(), flags))
        io_error(L"Cannot publish the item:\n" + to.wstring());
    ++state.published;
}

static bool in_tree(const fs::path& path, const fs::path& tree) {
    for (auto current = path; !current.empty();) {
        if (equal_path(current, tree)) return true;
        auto parent = current.parent_path();
        if (parent == current) break;
        current = std::move(parent);
    }
    return false;
}

static void perform_job(const Job& job, Publication& publication, const Progress& progress) {
    const auto& cancel = publication.cancel;
    const auto& selected = publication.inputs;
    if (packs(job.request.action)) {
        auto out = absolute_normal(job.destination);
        if (!equal_path(out.extension(), L".zip")) throw Failure{L"Choose an output filename ending in .zip."};
        auto source = selected.front();
        std::unique_ptr<Stage> stage;
        if (selected.size() > 1) {
            stage = std::make_unique<Stage>(fs::temp_directory_path());
            for (size_t i = 0; i < selected.size(); ++i) {
                const auto& item = selected[i];
                if (item.filename().empty()) throw Failure{L"Drive roots cannot be staged as part of a selection."};
                progress(item.filename().wstring(), L"Preparing item " + std::to_wstring(i + 1) +
                         L" of " + std::to_wstring(selected.size()));
                stage_input(item, stage->path / item.filename(), stage->path, cancel);
            }
            source = stage->path;
        }
        std::unique_ptr<Stage> replacement;
        auto output = out;
        if (destination_attributes(out) != INVALID_FILE_ATTRIBUTES) {
            auto parent = out.parent_path();
            if (in_tree(parent, source)) parent = source.parent_path();
            if (in_tree(parent, source))
                throw Failure{L"Choose an output outside the selected drive root to replace a ZIP."};
            replacement = std::make_unique<Stage>(parent);
            output = replacement->path / L"archive.zip";
        }
        progress(out.filename().wstring(), L"Preparing ZIP compression");
        std::vector<std::wstring> args{L"pack", L"zip", source.wstring(), output.wstring(), L"--mode", L"cpu",
                                      L"--level", std::to_wstring(job.level)};
        if (job.threads) {
            args.push_back(L"--threads");
            args.push_back(std::to_wstring(job.threads));
        }
        publication.meter.run(args, cancel, [&] { progress(out.filename().wstring(), L"Compressing to ZIP"); });
        if (replacement) {
            progress(out.filename().wstring(), L"Publishing ZIP");
            publish_item(output, out, publication);
        }
        return;
    }
    for (const auto& path : selected) codec_for(path);
    if (selected.size() > 1) {
        progress(L"", L"Preparing archives");
        Transfer combined;
        combined.known = true;
        for (const auto& archive : selected) {
            auto plan = run_engine({L"unpack", codec_for(archive), archive.wstring(), L"-", L"--mode", L"cpu"},
                                   cancel, true, {});
            combined.known = combined.known && plan.known;
            combined.total += plan.total;
            combined.files += plan.files;
        }
        publication.meter.plan = combined;
        publication.meter.observe({});
    }
    for (size_t i = 0; i < selected.size(); ++i) {
        poll(cancel);
        const auto& archive = selected[i];
        auto codec = codec_for(archive);
        auto stem = archive.stem();
        auto basename = stem.wstring();
        if (basename.empty() || basename.back() == L'.' || basename.back() == L' ' ||
            basename.find_first_of(L":<>\"|?*") != std::wstring::npos)
            throw Failure{L"The archive needs a usable Windows filename."};
        const auto sequence = std::to_wstring(i + 1) + L" of " + std::to_wstring(selected.size());
        progress(archive.filename().wstring(), L"Preparing archive " + sequence);
        const auto started = [&] { progress(archive.filename().wstring(), L"Extracting archive " + sequence); };
        bool here = job.request.action == Action::ExtractHere;
        auto parent = job.destination.empty() || here ? archive.parent_path() : absolute_normal(job.destination);
        Stage stage(parent);
        auto payload = stage.path / L"payload";
        if (codec == L"zip") {
            unpack(archive, codec, payload, cancel, publication.meter, started);
            progress(archive.filename().wstring(), L"Publishing verified files");
            if (here) publish_contents(payload, parent, publication);
            else publish_item(payload, parent / stem, publication);
        } else if (here) {
            unpack(archive, codec, payload, cancel, publication.meter, started);
            progress(archive.filename().wstring(), L"Publishing verified file");
            publish_item(payload, parent / stem, publication);
        } else {
            if (!CreateDirectoryW(payload.c_str(), nullptr)) io_error(L"Cannot create the staging folder.");
            unpack(archive, codec, payload / stem, cancel, publication.meter, started);
            progress(archive.filename().wstring(), L"Publishing verified file");
            publish_item(payload, parent / (basename + L"-extracted"), publication);
        }
    }
}

void perform(const Job& job, const std::atomic_bool& cancel, const Progress& progress,
             const Conflict& conflict, const Telemetry& telemetry) {
    if (job.request.inputs.empty()) throw Failure{L"Select at least one file or folder."};
    std::vector<fs::path> inputs;
    for (const auto& path : job.request.inputs) inputs.push_back(absolute_normal(path));
    Publication publication{inputs, cancel, conflict, Meter{telemetry}};
    try {
        perform_job(job, publication, progress);
    } catch (const Failure& error) {
        if (!publication.published) throw;
        throw Failure{error.message + L"\nSome verified items were already published."};
    }
}
}

