// What a report says about the player's computer, and the end of the game's last log.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "profile.h"

namespace launcher {

// key (os, cpu, gpu, driver, gpu_outras, ram, commit on Windows, memoria_livre on Linux, display), value
std::vector<std::pair<std::string, std::string>> SystemInfo();

// on Windows, the memory still free to commit (RAM + paging file not yet promised to programs), in MB; -1 elsewhere or
// unknown. Tests: LAUNCHER_COMMIT_MB=n pretends n MB free
int64_t FreeCommitMb();

// on Linux, how many processes of the launcher's cgroup (and so of the game it opened) the kernel's out-of-memory killer
// has ended (memory.events oom_kill, cgroup v2); -1 elsewhere or unknown. Tests: LAUNCHER_OOM_KILLS=file, the count
// read from that file (a fake game raises it)
int64_t OomKills();

// the newest file in a folder; empty when none
fs::path NewestFile(const fs::path& folder);
// a text file's last bytes, from a line's start
std::string FileTail(const fs::path& file, size_t max_bytes);
// the start and the end of a file, at most head + tail bytes, whole lines, a note where the middle was left out (a
// game's log: the start says the card, the monitor and how frames reach it; the end, how it stopped)
std::string FileHeadTail(const fs::path& file, size_t head, size_t tail);

}  // namespace launcher
