#include "explorer.h"
#include <cstdio>

int wmain(int argc, wchar_t** argv) {
    if (argc < 5) return 2;
    bz::Action action;
    if (!bz::parse_action(argv[2], action)) return 2;
    bz::Job job{{action}, argv[3]};
    for (int i = 4; i < argc; ++i) job.request.inputs.emplace_back(argv[i]);
    std::wstring decision = argv[1];
    try {
        bz::Transfer last;
        bz::perform(job, false, [](auto, auto) {}, [&](const auto& path, bool can_replace) {
            std::wprintf(L"%ls\n", can_replace ? L"replaceable" : L"protected");
            if (decision == L"cancel") return bz::ConflictChoice::Cancel;
            if (decision == L"replace" && can_replace) return bz::ConflictChoice::Replace;
            return bz::ConflictChoice::Skip;
        }, [&](bz::Transfer update) { last = std::move(update); });
        std::fprintf(stderr, "TOTAL %d %llu %llu %llu %llu %llu\n", last.known,
            (unsigned long long)last.total, (unsigned long long)last.bytes,
            (unsigned long long)last.files, (unsigned long long)last.completed,
            (unsigned long long)last.skipped);
        return 0;
    } catch (const bz::Cancelled&) {
        return 130;
    } catch (const bz::Failure& error) {
        std::fwprintf(stderr, L"%ls\n", error.message.c_str());
        return 1;
    }
}
