// speed.txt: how fast each sport ran, one block per session, written when the game ends (nothing goes to the card while
// it runs). Made for the question a PC cannot answer: does this console hold 60 pictures a second here, and if not, which
// thread is full? perf_diag.cpp gives it what it has counted every second anyway. perf.cfg `speed_report 0` turns it off.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace SpeedReport {

struct Scene {
    static constexpr int kSteps = 200;    // half a millisecond each
    static constexpr uint32_t kPauseUs = 100'000, kAwayUs = 2'000'000;
    uint64_t pictures = 0, late = 0, seconds = 0, slowSeconds = 0, gaps = 0;
    uint32_t pauses = 0, longestPauseUs = 0;
    uint32_t steps[kSteps + 1] = {};
    struct Load { double sum = 0; int peak = 0; };
    std::map<std::string, Load> threads;
    std::map<int, uint32_t> clocks;       // CPU MHz -> seconds

    double Percentile(double p) const {
        const uint64_t want = static_cast<uint64_t>(p * static_cast<double>(pictures ? pictures - 1 : 0) + 0.5);
        uint64_t seen = 0;
        for (int i = 0; i <= kSteps; ++i)
            if ((seen += steps[i]) > want) return (i + 1) * 0.5;
        return 0;
    }
};

class Report {
public:
    // Every sport has a folder of its own ("Stage/SwfScene/Kumite.carc"); the last such file names what is played.
    void File(const char* path) {
        if (path == nullptr) return;
        const std::string_view p(path);
        if (p.find("/SeqScene") != std::string_view::npos) {  // the menus between the sports
            std::lock_guard<std::mutex> lock(m_mutex);
            m_scene = "Menus";
            return;
        }
        const size_t end = p.find("Scene/");
        if (end == std::string_view::npos) return;
        const size_t from = p.rfind('/', end);
        const size_t start = from == std::string_view::npos ? 0 : from + 1, name = end + 6;
        std::string scene(p.substr(start, end - start));
        std::string_view file = p.substr(std::max(name, p.rfind('/') + 1));
        file = file.substr(0, file.find('.'));
        if (file.size() > 4 && file.substr(file.size() - 4) == "Mem1") file.remove_suffix(4);
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool same = m_scene.compare(0, scene.size(), scene) == 0 &&
                          (m_scene.size() == scene.size() || m_scene[scene.size()] == '/');
        if (p.find("Stage/") == std::string_view::npos || file == "Common") {  // names no mode: keep the one known
            if (!same) m_scene = scene;
            return;
        }
        m_scene = scene + "/" + std::string(file);
    }

    // One second: the times between its pictures, the sound gaps in it, and the line with "game#0=71% ... cpu=1020".
    void Second(const uint32_t* periodsUs, uint32_t count, uint64_t gaps, const std::string& line) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (count == 0) return;
        Scene& s = m_scenes[m_scene];
        uint32_t late = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t us = periodsUs[i];
            if (us >= Scene::kAwayUs) continue;  // in the HOME menu or asleep
            if (us >= Scene::kPauseUs) {         // loading: not a slow picture but a pause
                ++s.pauses;
                s.longestPauseUs = std::max(s.longestPauseUs, us);
                continue;
            }
            ++s.pictures;
            late += us > 17'500;
            ++s.steps[std::min<uint32_t>(us / 500, Scene::kSteps)];
        }
        s.late += late;
        s.gaps += gaps;
        ++s.seconds;
        s.slowSeconds += late > 3;
        size_t at = line.find("| cpu ");
        if (at == std::string::npos) return;
        const char* c = line.c_str() + at + 6;
        while (*c != '\0' && *c != '|') {
            const char* equal = std::strchr(c, '=');
            if (equal == nullptr) break;
            const int percent = std::atoi(equal + 1);
            Scene::Load& load = s.threads[std::string(c, equal)];
            load.sum += percent;
            load.peak = std::max(load.peak, percent);
            const char* space = std::strchr(equal, ' ');
            if (space == nullptr) break;
            c = space + 1;
        }
        if ((at = line.find("clk MHz cpu=")) != std::string::npos) ++s.clocks[std::atoi(line.c_str() + at + 12)];
    }

    std::string Text() {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string out;
        char part[256];
        for (const auto& [name, s] : m_scenes) {
            if (s.pictures < 300) continue;  // five seconds at least
            std::snprintf(part, sizeof(part),
                          "%-26s %5llu s  late pictures %5.2f %%  seconds below 57 fps %llu  picture time ms: half %.1f, 95 %% "
                          "%.1f, 99 %% %.1f  pauses %u (longest %u ms)  sound gaps %llu\n",
                          name.empty() ? "start and title" : name.c_str(), static_cast<unsigned long long>(s.seconds),
                          100.0 * static_cast<double>(s.late) / static_cast<double>(s.pictures),
                          static_cast<unsigned long long>(s.slowSeconds), s.Percentile(0.5), s.Percentile(0.95),
                          s.Percentile(0.99), s.pauses, s.longestPauseUs / 1000, static_cast<unsigned long long>(s.gaps));
            out += part;
            std::vector<std::pair<std::string, Scene::Load>> threads(s.threads.begin(), s.threads.end());
            std::sort(threads.begin(), threads.end(), [](const auto& a, const auto& b) { return a.second.sum > b.second.sum; });
            out += "    threads, mean/highest %:";
            for (size_t i = 0; i < threads.size() && i < 7; ++i) {
                std::snprintf(part, sizeof(part), " %s %.0f/%d", threads[i].first.c_str(),
                              threads[i].second.sum / static_cast<double>(s.seconds), threads[i].second.peak);
                out += part;
            }
            out += "   CPU MHz:";
            for (const auto& [mhz, seconds] : s.clocks) {
                std::snprintf(part, sizeof(part), " %d for %u s", mhz, seconds);
                out += part;
            }
            out += '\n';
        }
        return out;
    }

    // Appends the session; past 64 KB the file starts again and the old one stays as speed.txt.old.
    void Write(const char* path, const char* heading) {
        const std::string text = Text();
        if (text.empty()) return;
        std::FILE* f = std::fopen(path, "ab");
        if (f == nullptr) return;
        std::fseek(f, 0, SEEK_END);
        if (std::ftell(f) > 64 * 1024) {
            std::fclose(f);
            const std::string old = std::string(path) + ".old";
            std::remove(old.c_str());
            std::rename(path, old.c_str());
            if ((f = std::fopen(path, "ab")) == nullptr) return;
        }
        std::fprintf(f, "== %s\n", heading);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }

private:
    std::mutex m_mutex;
    std::string m_scene;
    std::map<std::string, Scene> m_scenes;
};

inline Report& Instance() {
    static Report* report = new Report;  // never destroyed: threads may still add to it while the program ends
    return *report;
}

}  // namespace SpeedReport
