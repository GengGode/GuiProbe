// 色块反应游戏：用参考运行时直接承载窗口、渲染和输入，用来测量 AI 的读图与操作效率。
// 目标位置/颜色只存在于画面中，探针状态故意不暴露，必须通过截图找到色块。

#include "reference_runtime/runtime_visualizer.h"

#include <glad/glad.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using steady = std::chrono::steady_clock;

constexpr int default_rounds = 10;
constexpr int default_width = 960;
constexpr int default_height = 640;
constexpr int default_block_size = 72;
constexpr int default_margin = 32;
constexpr int window_x = 80;
constexpr int window_y = 80;
constexpr int max_view_extent = 8192;
constexpr int max_rounds = 10'000'000;
constexpr float background_r = 18.0f / 255.0f;
constexpr float background_g = 22.0f / 255.0f;
constexpr float background_b = 30.0f / 255.0f;

struct rgb
{
    std::uint8_t r, g, b;
};

// 高饱和、彼此差异明显的调色板；背景为深色。
constexpr rgb palette[] = {
    { 235, 64, 52 },   { 52, 199, 89 },   { 52, 120, 246 },  { 255, 204, 0 },   { 175, 82, 222 },
    { 255, 128, 0 },   { 0, 199, 190 },   { 255, 105, 180 }, { 255, 255, 255 }, { 144, 190, 109 },
};
constexpr int palette_size = static_cast<int>(sizeof(palette) / sizeof(palette[0]));

struct options
{
    std::uint64_t seed = 0;
    bool seed_given = false;
    int rounds = default_rounds;
    int width = default_width;
    int height = default_height;
    int block_size = default_block_size;
    int margin = default_margin;
    bool probe = true;
    bool dump = false;
    bool help = false;
    std::string application = "ColorBlockGame";
    std::string log_dir;
};

struct target
{
    int round = 0;
    int x = 0, y = 0, w = 0, h = 0;
    std::uint8_t r = 255, g = 255, b = 255;
};

struct active_round
{
    target t{};
    bool active = false;
    bool shown = false;
    double activated_ms = 0.0;
    double shown_ms = 0.0;
    int clicks = 0;
    int misses = 0;
    bool has_first_click = false;
    double first_click_ms = 0.0;
};

struct round_record
{
    target t{};
    bool visible_timing = false;
    double activated_ms = 0.0;
    double shown_ms = 0.0;
    double hit_ms = 0.0;
    double reaction_ms = 0.0;
    double cycle_ms = 0.0;
    int clicks = 0;
    int misses = 0;
    bool has_first_click = false;
    double first_click_ms = 0.0;
};

struct stats_summary
{
    int count = 0;
    double min = 0.0;
    double max = 0.0;
    double mean = 0.0;
    double median = 0.0;
    double stdev = 0.0;
    double p95 = 0.0;
};

bool parse_int_value(std::string_view text, int& value)
{
    int parsed = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (ec != std::errc{} || ptr != text.data() + text.size())
        return false;
    value = parsed;
    return true;
}

bool parse_u64_value(std::string_view text, std::uint64_t& value)
{
    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty())
        return false;
    std::uint64_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed, base);
    if (ec != std::errc{} || ptr != text.data() + text.size())
        return false;
    value = parsed;
    return true;
}

std::uint64_t mix64(std::uint64_t z)
{
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

std::uint64_t random_seed()
{
    const auto high = static_cast<std::uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    const auto steady_count = static_cast<std::uint64_t>(steady::now().time_since_epoch().count());
    std::uint64_t entropy = 0;
    try
    {
        std::random_device device;
        entropy = (static_cast<std::uint64_t>(device()) << 32) ^ static_cast<std::uint64_t>(device());
    }
    catch (...)
    {
        entropy = 0;
    }
    return mix64(high ^ (steady_count << 1) ^ entropy ^ 0x9e3779b97f4a7c15ULL);
}

int process_id()
{
#ifdef _WIN32
    return static_cast<int>(GetCurrentProcessId());
#else
    return static_cast<int>(::getpid());
#endif
}

class deterministic_rng
{
public:
    explicit deterministic_rng(std::uint64_t seed) : state_(seed) {}

    std::uint64_t next()
    {
        state_ += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = state_;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    // 无偏的有界取值；调用方保证 bound > 0。
    std::uint32_t below(std::uint32_t bound)
    {
        const std::uint64_t range = std::uint64_t(1) << 32;
        const std::uint64_t limit = range - (range % bound);
        for (;;)
        {
            const std::uint64_t value = next() >> 32;
            if (value < limit)
                return static_cast<std::uint32_t>(value % bound);
        }
    }

private:
    std::uint64_t state_;
};

class target_source
{
public:
    target_source(std::uint64_t seed, int block_size, int margin) : rng_(seed), block_(block_size), margin_(margin) {}

    target next(int round, int width, int height)
    {
        const int usable_width = std::max(0, width - 2 * margin_ - block_);
        const int usable_height = std::max(0, height - 2 * margin_ - block_);

        // 先选颜色再选位置，顺序固定，保证跨次运行序列一致。
        int color_index = static_cast<int>(rng_.below(static_cast<std::uint32_t>(palette_size)));
        if (palette_size > 1 && color_index == last_color_)
            color_index = (color_index + 1) % palette_size;
        last_color_ = color_index;

        const int x = margin_ + static_cast<int>(rng_.below(static_cast<std::uint32_t>(usable_width + 1)));
        const int y = margin_ + static_cast<int>(rng_.below(static_cast<std::uint32_t>(usable_height + 1)));

        target result;
        result.round = round;
        result.x = x;
        result.y = y;
        result.w = block_;
        result.h = block_;
        result.r = palette[color_index].r;
        result.g = palette[color_index].g;
        result.b = palette[color_index].b;

        std::string canonical;
        canonical.reserve(64);
        canonical += std::to_string(result.round);
        canonical.push_back(',');
        canonical += std::to_string(result.x);
        canonical.push_back(',');
        canonical += std::to_string(result.y);
        canonical.push_back(',');
        canonical += std::to_string(result.w);
        canonical.push_back(',');
        canonical += std::to_string(result.h);
        canonical.push_back(',');
        canonical += std::to_string(result.r);
        canonical.push_back(',');
        canonical += std::to_string(result.g);
        canonical.push_back(',');
        canonical += std::to_string(result.b);
        for (const unsigned char c : canonical)
        {
            hash_ ^= c;
            hash_ *= 1099511628211ULL;
        }
        return result;
    }

    std::string sequence_hash() const
    {
        char buffer[19];
        std::snprintf(buffer, sizeof(buffer), "0x%016llx", static_cast<unsigned long long>(hash_));
        return buffer;
    }

private:
    deterministic_rng rng_;
    int block_;
    int margin_;
    int last_color_ = -1;
    std::uint64_t hash_ = 14695981039346656037ULL;
};

std::string json_quote(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const unsigned char c : text)
    {
        switch (c)
        {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20)
                {
                    char buffer[7];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned int>(c));
                    out += buffer;
                }
                else
                    out.push_back(static_cast<char>(c));
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string format_fixed(double value, int precision)
{
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

class json_line
{
public:
    json_line& str(std::string_view key, std::string_view value)
    {
        key_(key);
        object_ += json_quote(value);
        return *this;
    }

    json_line& num(std::string_view key, long long value)
    {
        key_(key);
        object_ += std::to_string(value);
        return *this;
    }

    json_line& real(std::string_view key, double value, int precision = 3)
    {
        key_(key);
        object_ += format_fixed(value, precision);
        return *this;
    }

    json_line& boolean(std::string_view key, bool value)
    {
        key_(key);
        object_ += value ? "true" : "false";
        return *this;
    }

    json_line& raw(std::string_view key, std::string_view value)
    {
        key_(key);
        object_ += value;
        return *this;
    }

    json_line& null(std::string_view key)
    {
        key_(key);
        object_ += "null";
        return *this;
    }

    std::string finish() const { return object_ + "}"; }

private:
    void key_(std::string_view key)
    {
        if (!first_)
            object_ += ',';
        first_ = false;
        object_ += json_quote(key);
        object_ += ':';
    }

    std::string object_{ "{" };
    bool first_ = true;
};

std::string rect_json(const target& t)
{
    return "[" + std::to_string(t.x) + "," + std::to_string(t.y) + "," + std::to_string(t.w) + "," + std::to_string(t.h) + "]";
}

std::string rgb_json(const target& t)
{
    return "[" + std::to_string(static_cast<int>(t.r)) + "," + std::to_string(static_cast<int>(t.g)) + "," +
           std::to_string(static_cast<int>(t.b)) + "]";
}

std::string palette_json()
{
    std::string out = "[";
    for (int i = 0; i < palette_size; ++i)
    {
        if (i)
            out.push_back(',');
        out += "[" + std::to_string(static_cast<int>(palette[i].r)) + "," + std::to_string(static_cast<int>(palette[i].g)) + "," +
               std::to_string(static_cast<int>(palette[i].b)) + "]";
    }
    out.push_back(']');
    return out;
}

std::tm utc_tm(std::time_t value)
{
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &value);
#else
    gmtime_r(&value, &tm);
#endif
    return tm;
}

std::string utc_iso(std::chrono::system_clock::time_point time_point)
{
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(time_point.time_since_epoch()).count();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(time_point);
    const std::tm tm = utc_tm(seconds);
    char buffer[64];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &tm);
    const int milli_part = static_cast<int>((millis % 1000 + 1000) % 1000);
    char out[80];
    std::snprintf(out, sizeof(out), "%s.%03dZ", buffer, milli_part);
    return out;
}

std::string utc_compact(std::chrono::system_clock::time_point time_point)
{
    const std::time_t seconds = std::chrono::system_clock::to_time_t(time_point);
    const std::tm tm = utc_tm(seconds);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &tm);
    return buffer;
}

stats_summary summarize(std::vector<double> values)
{
    stats_summary summary;
    summary.count = static_cast<int>(values.size());
    if (values.empty())
        return summary;

    std::sort(values.begin(), values.end());
    summary.min = values.front();
    summary.max = values.back();
    double total = 0.0;
    for (const double value : values)
        total += value;
    summary.mean = total / static_cast<double>(values.size());
    if (values.size() % 2 == 1)
        summary.median = values[values.size() / 2];
    else
        summary.median = (values[values.size() / 2 - 1] + values[values.size() / 2]) / 2.0;

    double variance = 0.0;
    for (const double value : values)
    {
        const double delta = value - summary.mean;
        variance += delta * delta;
    }
    summary.stdev = std::sqrt(variance / static_cast<double>(values.size()));

    const std::size_t p95_index = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(values.size()))) - 1;
    summary.p95 = values[std::min(p95_index, values.size() - 1)];
    return summary;
}

std::string summary_json(const stats_summary& summary)
{
    json_line line;
    line.num("count", summary.count);
    if (summary.count == 0)
    {
        line.null("min");
        line.null("max");
        line.null("mean");
        line.null("median");
        line.null("stdev");
        line.null("p95");
    }
    else
    {
        line.real("min", summary.min);
        line.real("max", summary.max);
        line.real("mean", summary.mean);
        line.real("median", summary.median);
        line.real("stdev", summary.stdev);
        line.real("p95", summary.p95);
    }
    return line.finish();
}

std::string summary_line(const stats_summary& summary)
{
    if (summary.count == 0)
        return "n=0";
    return "n=" + std::to_string(summary.count) + " mean=" + format_fixed(summary.mean, 2) + " median=" + format_fixed(summary.median, 2) +
           " min=" + format_fixed(summary.min, 2) + " max=" + format_fixed(summary.max, 2) + " p95=" + format_fixed(summary.p95, 2) +
           " stdev=" + format_fixed(summary.stdev, 2);
}

bool write_text_file(const fs::path& path, std::string_view text, std::string& error)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open())
    {
        error = "cannot open " + path.string();
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file)
    {
        error = "cannot write " + path.string();
        return false;
    }
    return true;
}

class session_log
{
public:
    bool open(const fs::path& directory, std::string& error)
    {
        std::error_code ec;
        if (fs::exists(directory, ec) && !fs::is_directory(directory, ec))
        {
            error = directory.string() + " exists and is not a directory";
            return false;
        }
        fs::create_directories(directory, ec);
        if (ec)
        {
            error = "cannot create " + directory.string() + ": " + ec.message();
            return false;
        }
        directory_ = directory;
        origin_ = steady::now();
        file_.open(directory_ / "events.jsonl", std::ios::binary | std::ios::trunc);
        if (!file_.is_open())
        {
            error = "cannot open " + (directory_ / "events.jsonl").string();
            return false;
        }
        return true;
    }

    double now_ms() const { return std::chrono::duration<double, std::milli>(steady::now() - origin_).count(); }

    void write(std::string_view line)
    {
        std::lock_guard lock(mutex_);
        if (!file_.is_open())
            return;
        file_.write(line.data(), static_cast<std::streamsize>(line.size()));
        file_.put('\n');
        file_.flush();
    }

    void close()
    {
        std::lock_guard lock(mutex_);
        if (file_.is_open())
        {
            file_.flush();
            file_.close();
        }
    }

    const fs::path& directory() const { return directory_; }
    fs::path path(std::string_view name) const { return directory_ / fs::path(name); }

private:
    std::mutex mutex_;
    std::ofstream file_;
    fs::path directory_;
    steady::time_point origin_{};
};

class color_block_game
{
public:
    color_block_game(runtime_visualizer& visualizer, const options& opts, session_log& log)
        : visualizer_(visualizer), options_(opts), log_(log), source_(opts.seed, opts.block_size, opts.margin)
    {
        started_utc_ = utc_iso(std::chrono::system_clock::now());

        json_line line;
        line.str("event", "session_start");
        line.real("t_ms", log_.now_ms(), 3);
        line.str("utc", started_utc_);
        line.num("pid", process_id());
        line.num("rounds", options_.rounds);
        line.num("width", options_.width);
        line.num("height", options_.height);
        line.num("block_size", options_.block_size);
        line.num("margin", options_.margin);
        line.num("window_x", window_x);
        line.num("window_y", window_y);
        line.str("seed", std::to_string(options_.seed));
        line.str("application", options_.application);
        line.boolean("probe", options_.probe);
        line.boolean("probe_shutdown", true);
        line.str("generator", "splitmix64/fnv1a-target-v1");
        line.raw("palette", palette_json());
        line.str("log_dir", log_.directory().string());
        log_.write(line.finish());
    }

    void register_callbacks()
    {
        visualizer_.register_render([this](const runtime_visualizer::frame_target& target) { render(target); });
        visualizer_.register_frame_ready([this] { on_frame_ready(); });
        visualizer_.register_resize([this](int width, int height) { on_resize(width, height); });
        visualizer_.register_destroy([this] { request_exit(); });
        visualizer_.register_mouse_button([this](int button, int action, double x, double y, int) { on_mouse_button(button, action, x, y); });
        visualizer_.register_key([this](int key, int, int action, int) {
            if (key == 256 && action == 1)
                request_exit();
        });
        visualizer_.register_probe_state([this] { return probe_state_json(); });
        visualizer_.register_click_result([this] { return click_result(); });

        if (options_.probe)
        {
            visualizer_.enable_probe(runtime_visualizer::probe_options{
                .application = options_.application,
                .allow_shutdown = true,
            });
        }
    }

    void wait_for_exit()
    {
        std::unique_lock lock(exit_mutex_);
        exit_cv_.wait(lock, [this] { return exit_requested_; });
    }

    void finalize()
    {
        {
            std::lock_guard lock(mutex_);
            if (finalized_)
                return;
            if (!finished_)
                ended_ms_ = log_.now_ms();
            finalized_ = true;

            const double ended = ended_ms_;
            json_line line;
            line.str("event", "session_end");
            line.real("t_ms", log_.now_ms());
            line.boolean("finished", finished_);
            line.str("end_reason", finished_ ? "completed" : "session_exit");
            line.num("rounds_spawned", rounds_spawned_);
            line.num("rounds_completed", hits_);
            line.num("clicks_total", clicks_total_);
            line.num("misses_total", misses_);
            line.real("game_duration_ms", started_ ? ended - game_started_ms_ : 0.0);
            line.str("sequence_hash", source_.sequence_hash());
            line.str("stats_file", (log_.directory() / "stats.json").string());
            log_.write(line.finish());
        }
        write_outputs();
    }

    std::string summary()
    {
        std::lock_guard lock(mutex_);
        return build_summary_locked();
    }

private:
    void request_exit()
    {
        {
            std::lock_guard lock(exit_mutex_);
            exit_requested_ = true;
        }
        exit_cv_.notify_all();
    }

    void spawn_target_locked(int width, int height)
    {
        const target next_target = source_.next(rounds_spawned_ + 1, width, height);
        current_ = active_round{};
        current_.t = next_target;
        current_.active = true;
        current_.activated_ms = log_.now_ms();
        ++rounds_spawned_;

        json_line line;
        line.str("event", "target_spawned");
        line.real("t_ms", current_.activated_ms);
        line.num("round", next_target.round);
        line.raw("rect", rect_json(next_target));
        line.raw("rgb", rgb_json(next_target));
        line.num("viewport_width", width);
        line.num("viewport_height", height);
        line.boolean("layout_valid", width >= options_.block_size + 2 * options_.margin &&
                                         height >= options_.block_size + 2 * options_.margin);
        log_.write(line.finish());
    }

    void render(const runtime_visualizer::frame_target& frame)
    {
        target draw_target{};
        bool has_target = false;
        {
            std::lock_guard lock(mutex_);
            view_width_.store(frame.width, std::memory_order_relaxed);
            view_height_.store(frame.height, std::memory_order_relaxed);

            if (!started_ && frame.width > 0 && frame.height > 0)
            {
                started_ = true;
                game_started_ms_ = log_.now_ms();
                game_started_utc_ = utc_iso(std::chrono::system_clock::now());
                spawn_target_locked(frame.width, frame.height);
            }
            if (started_ && !finished_ && current_.active)
            {
                draw_target = current_.t;
                has_target = true;
            }
            last_drawn_round_ = has_target ? draw_target.round : 0;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, frame.framebuffer);
        glViewport(0, 0, frame.width, frame.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(background_r, background_g, background_b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        if (has_target)
        {
            glEnable(GL_SCISSOR_TEST);
            glScissor(draw_target.x, frame.height - (draw_target.y + draw_target.h), draw_target.w, draw_target.h);
            glClearColor(draw_target.r / 255.0f, draw_target.g / 255.0f, draw_target.b / 255.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
        }
    }

    void on_frame_ready()
    {
        const int drawn_round = last_drawn_round_;
        if (drawn_round <= 0)
            return;

        std::lock_guard lock(mutex_);
        if (!started_ || finished_ || !current_.active || current_.t.round != drawn_round || current_.shown)
            return;

        const double now = log_.now_ms();
        current_.shown = true;
        current_.shown_ms = now;

        json_line line;
        line.str("event", "target_visible");
        line.real("t_ms", now);
        line.num("round", drawn_round);
        line.real("spawn_to_visible_ms", now - current_.activated_ms);
        log_.write(line.finish());
    }

    void on_resize(int width, int height)
    {
        view_width_.store(width, std::memory_order_relaxed);
        view_height_.store(height, std::memory_order_relaxed);

        std::lock_guard lock(mutex_);
        if (!started_)
            return;

        json_line line;
        line.str("event", "view_resized");
        line.real("t_ms", log_.now_ms());
        line.num("width", width);
        line.num("height", height);
        line.num("round", current_.active ? current_.t.round : rounds_spawned_);
        line.boolean("layout_valid", width >= options_.block_size + 2 * options_.margin &&
                                         height >= options_.block_size + 2 * options_.margin);
        log_.write(line.finish());
    }

    void on_mouse_button(int button, int action, double x, double y)
    {
        if (button != 0)
            return;
        if (action == 1)
        {
            left_pressed_ = true;
            return;
        }
        // 只处理与按下配对的左键释放，忽略重复或孤立的释放事件。
        if (action != 0 || !left_pressed_)
            return;
        left_pressed_ = false;

        bool just_finished = false;
        bool need_title = false;
        bool need_redraw = false;
        std::string title;

        {
            const std::lock_guard lock(mutex_);
            if (!started_ || finished_ || !current_.active)
            {
                last_click_target_.clear();
                return;
            }

            const double now = log_.now_ms();
            active_round& round = current_;
            const bool hit = x >= static_cast<double>(round.t.x) && x < static_cast<double>(round.t.x + round.t.w) &&
                             y >= static_cast<double>(round.t.y) && y < static_cast<double>(round.t.y + round.t.h);

            ++clicks_total_;
            ++round.clicks;
            const double basis = round.shown ? round.shown_ms : round.activated_ms;
            if (!round.has_first_click)
            {
                round.has_first_click = true;
                round.first_click_ms = now - basis;
            }

            {
                json_line line;
                line.str("event", "click");
                line.real("t_ms", now);
                line.num("round", round.t.round);
                line.real("x", x, 2);
                line.real("y", y, 2);
                line.boolean("hit", hit);
                line.real("since_spawn_ms", now - round.activated_ms);
                if (round.shown)
                    line.real("since_visible_ms", now - round.shown_ms);
                else
                    line.null("since_visible_ms");
                line.num("clicks_in_round", round.clicks);
                line.num("misses_in_round", round.misses);
                log_.write(line.finish());
            }

            if (!hit)
            {
                ++misses_;
                ++round.misses;
                last_click_target_.clear();
                need_title = true;
            }
            else
            {
                ++hits_;
                const double reaction = now - basis;
                const double cycle = now - round.activated_ms;

                round_record record;
                record.t = round.t;
                record.visible_timing = round.shown;
                record.activated_ms = round.activated_ms;
                record.shown_ms = round.shown ? round.shown_ms : 0.0;
                record.hit_ms = now;
                record.reaction_ms = reaction;
                record.cycle_ms = cycle;
                record.clicks = round.clicks;
                record.misses = round.misses;
                record.has_first_click = round.has_first_click;
                record.first_click_ms = round.first_click_ms;
                records_.push_back(record);

                last_hit_round_ = round.t.round;
                last_hit_reaction_ms_ = reaction;
                last_hit_misses_ = round.misses;
                has_last_hit_ = true;
                last_click_target_ = "main/target/" + std::to_string(round.t.round);

                {
                    json_line line;
                    line.str("event", "target_hit");
                    line.real("t_ms", now);
                    line.num("round", round.t.round);
                    line.raw("rect", rect_json(round.t));
                    line.raw("rgb", rgb_json(round.t));
                    line.real("spawned_ms", round.activated_ms);
                    if (round.shown)
                        line.real("visible_ms", round.shown_ms);
                    else
                        line.null("visible_ms");
                    line.str("timing_basis", round.shown ? "visible" : "spawn");
                    line.real("reaction_ms", reaction);
                    line.real("cycle_ms", cycle);
                    line.real("first_click_ms", round.first_click_ms);
                    line.num("clicks", round.clicks);
                    line.num("misses", round.misses);
                    line.num("hits_total", hits_);
                    line.num("misses_total", misses_);
                    log_.write(line.finish());
                }

                round.active = false;
                if (options_.rounds > 0 && hits_ >= options_.rounds)
                {
                    finished_ = true;
                    finished_ms_ = now;
                    ended_ms_ = now;
                    finished_utc_ = utc_iso(std::chrono::system_clock::now());
                    just_finished = true;

                    json_line line;
                    line.str("event", "game_finished");
                    line.real("t_ms", now);
                    line.num("rounds_completed", hits_);
                    line.num("clicks_total", clicks_total_);
                    line.num("misses_total", misses_);
                    line.real("duration_ms", now - game_started_ms_);
                    line.str("sequence_hash", source_.sequence_hash());
                    log_.write(line.finish());
                }
                else
                {
                    int width = view_width_.load(std::memory_order_relaxed);
                    int height = view_height_.load(std::memory_order_relaxed);
                    if (width <= 0 || height <= 0)
                    {
                        width = options_.width;
                        height = options_.height;
                    }
                    spawn_target_locked(width, height);
                }
                need_title = true;
                need_redraw = true;
            }
            title = build_title_locked();
        }

        if (need_redraw)
            visualizer_.request_redraw();
        if (need_title)
            visualizer_.set_title(title.c_str());
        if (just_finished)
        {
            write_outputs();
            std::cout << "game finished; stats written to " << (log_.directory() / "stats.json").string() << "\n" << std::flush;
        }
    }

    std::string build_title_locked() const
    {
        char buffer[256];
        if (finished_)
            std::snprintf(buffer, sizeof(buffer), "Color Block Game | finished %d/%d | misses %d", hits_, options_.rounds, misses_);
        else if (options_.rounds > 0)
            std::snprintf(buffer, sizeof(buffer), "Color Block Game | round %d/%d | hits %d | misses %d", rounds_spawned_, options_.rounds, hits_,
                          misses_);
        else
            std::snprintf(buffer, sizeof(buffer), "Color Block Game | round %d | hits %d | misses %d", rounds_spawned_, hits_, misses_);
        return buffer;
    }

    std::string probe_state_json()
    {
        std::lock_guard lock(mutex_);
        json_line line;
        line.str("game", "color_block");
        line.num("round", current_.active ? current_.t.round : rounds_spawned_);
        line.num("rounds_requested", options_.rounds);
        line.num("rounds_completed", hits_);
        line.num("rounds_spawned", rounds_spawned_);
        line.num("hits", hits_);
        line.num("misses", misses_);
        line.num("clicks", clicks_total_);
        line.boolean("started", started_);
        line.boolean("active", started_ && !finished_ && current_.active);
        line.boolean("finished", finished_);
        if (has_last_hit_)
        {
            line.num("last_hit_round", last_hit_round_);
            line.real("last_hit_reaction_ms", last_hit_reaction_ms_);
            line.num("last_hit_misses", last_hit_misses_);
        }
        else
        {
            line.null("last_hit_round");
            line.null("last_hit_reaction_ms");
            line.null("last_hit_misses");
        }
        return line.finish();
    }

    std::string click_result()
    {
        std::lock_guard lock(mutex_);
        return last_click_target_;
    }

    std::string build_stats_json_locked() const
    {
        const double ended = (finished_ || finalized_) ? ended_ms_ : log_.now_ms();
        std::vector<double> reactions;
        std::vector<double> first_clicks;
        for (const round_record& record : records_)
        {
            reactions.push_back(record.reaction_ms);
            if (record.has_first_click)
                first_clicks.push_back(record.first_click_ms);
        }
        const stats_summary reaction_summary = summarize(reactions);
        const stats_summary first_click_summary = summarize(first_clicks);

        json_line line;
        line.str("game", "color_block");
        line.num("schema_version", 1);
        line.num("pid", process_id());
        line.str("seed", std::to_string(options_.seed));
        line.str("session_started_utc", started_utc_);
        line.str("game_started_utc", game_started_utc_);
        line.str("ended_utc", finished_ ? finished_utc_ : utc_iso(std::chrono::system_clock::now()));
        line.real("session_duration_ms", ended);
        line.real("game_duration_ms", started_ ? ended - game_started_ms_ : 0.0);
        line.boolean("finished", finished_);
        line.str("end_reason", finished_ ? "completed" : "session_exit");

        {
            json_line config;
            config.num("rounds_requested", options_.rounds);
            config.num("width", options_.width);
            config.num("height", options_.height);
            config.num("block_size", options_.block_size);
            config.num("margin", options_.margin);
            config.num("window_x", window_x);
            config.num("window_y", window_y);
            config.str("application", options_.application);
            config.boolean("probe", options_.probe);
            config.boolean("probe_shutdown", true);
            config.raw("palette", palette_json());
            config.str("generator", "splitmix64/fnv1a-target-v1");
            line.raw("config", config.finish());
        }
        {
            json_line rounds;
            rounds.num("requested", options_.rounds);
            rounds.num("spawned", rounds_spawned_);
            rounds.num("completed", hits_);
            rounds.boolean("active", started_ && !finished_ && current_.active);
            line.raw("rounds", rounds.finish());
        }
        {
            const double accuracy = clicks_total_ > 0 ? static_cast<double>(hits_) / static_cast<double>(clicks_total_) : 0.0;
            const double clicks_per_hit = hits_ > 0 ? static_cast<double>(clicks_total_) / static_cast<double>(hits_) : 0.0;
            json_line clicks;
            clicks.num("total", clicks_total_);
            clicks.num("hits", hits_);
            clicks.num("misses", misses_);
            clicks.real("accuracy", accuracy, 4);
            clicks.real("clicks_per_hit", clicks_per_hit, 4);
            line.raw("clicks", clicks.finish());
        }
        line.raw("reaction_ms", summary_json(reaction_summary));
        line.raw("first_click_ms", summary_json(first_click_summary));
        line.str("sequence_hash", source_.sequence_hash());
        line.str("events_file", "events.jsonl");
        line.str("stats_file", "stats.json");
        line.str("summary_file", "summary.txt");
        line.str("timing_definition",
                 "reaction_ms = visible frame to hitting click (spawn fallback if the frame was never marked visible); "
                 "cycle_ms = target spawn to hitting click; first_click_ms = visible frame to the first click in a round");

        std::string details = "[";
        for (std::size_t i = 0; i < records_.size(); ++i)
        {
            if (i)
                details.push_back(',');
            const round_record& record = records_[i];
            json_line item;
            item.num("round", record.t.round);
            item.raw("rect", rect_json(record.t));
            item.raw("rgb", rgb_json(record.t));
            item.real("spawned_ms", record.activated_ms);
            if (record.visible_timing)
                item.real("visible_ms", record.shown_ms);
            else
                item.null("visible_ms");
            item.real("hit_ms", record.hit_ms);
            item.str("timing_basis", record.visible_timing ? "visible" : "spawn");
            item.real("reaction_ms", record.reaction_ms);
            item.real("cycle_ms", record.cycle_ms);
            item.real("first_click_ms", record.first_click_ms);
            item.num("clicks", record.clicks);
            item.num("misses", record.misses);
            details += item.finish();
        }
        details.push_back(']');
        line.raw("rounds_detail", details);
        return line.finish();
    }

    std::string build_summary_locked() const
    {
        const double ended = (finished_ || finalized_) ? ended_ms_ : log_.now_ms();
        std::vector<double> reactions;
        std::vector<double> first_clicks;
        for (const round_record& record : records_)
        {
            reactions.push_back(record.reaction_ms);
            if (record.has_first_click)
                first_clicks.push_back(record.first_click_ms);
        }
        const stats_summary reaction_summary = summarize(reactions);
        const stats_summary first_click_summary = summarize(first_clicks);
        const double accuracy = clicks_total_ > 0 ? static_cast<double>(hits_) / static_cast<double>(clicks_total_) : 0.0;

        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "Color Block Game\n";
        out << "  log directory : " << log_.directory().string() << "\n";
        out << "  seed          : " << options_.seed << "\n";
        out << "  finished      : " << (finished_ ? "yes" : "no") << "\n";
        out << "  rounds        : " << hits_ << " completed, " << rounds_spawned_ << " spawned, " << options_.rounds
            << " requested (0 = endless)\n";
        out << "  clicks        : " << clicks_total_ << " total, " << hits_ << " hits, " << misses_ << " misses, accuracy "
            << format_fixed(accuracy * 100.0, 2) << "%\n";
        out << "  reaction ms   : " << summary_line(reaction_summary) << "\n";
        out << "  first click ms: " << summary_line(first_click_summary) << "\n";
        out << "  game duration : " << format_fixed(started_ ? ended - game_started_ms_ : 0.0, 2) << " ms\n";
        out << "  sequence hash : " << source_.sequence_hash() << "\n";
        out << "  stats file    : " << (log_.directory() / "stats.json").string() << "\n";
        return out.str();
    }

    void write_outputs()
    {
        std::string stats_text;
        std::string summary_text;
        {
            const std::lock_guard lock(mutex_);
            stats_text = build_stats_json_locked();
            summary_text = build_summary_locked();
        }

        std::string error;
        if (!write_text_file(log_.path("stats.json"), stats_text, error))
            std::cerr << "warning: " << error << "\n";
        if (!write_text_file(log_.path("summary.txt"), summary_text, error))
            std::cerr << "warning: " << error << "\n";
    }

    runtime_visualizer& visualizer_;
    options options_;
    session_log& log_;
    target_source source_;

    mutable std::mutex mutex_;
    std::atomic<int> view_width_{ 0 };
    std::atomic<int> view_height_{ 0 };
    bool started_ = false;
    bool finished_ = false;
    bool finalized_ = false;
    int rounds_spawned_ = 0;
    int hits_ = 0;
    int misses_ = 0;
    int clicks_total_ = 0;
    active_round current_;
    std::vector<round_record> records_;
    std::string last_click_target_;
    bool has_last_hit_ = false;
    int last_hit_round_ = 0;
    double last_hit_reaction_ms_ = 0.0;
    int last_hit_misses_ = 0;
    double game_started_ms_ = 0.0;
    double finished_ms_ = 0.0;
    double ended_ms_ = 0.0;
    std::string started_utc_;
    std::string game_started_utc_;
    std::string finished_utc_;

    bool left_pressed_ = false;
    int last_drawn_round_ = 0;

    std::mutex exit_mutex_;
    std::condition_variable exit_cv_;
    bool exit_requested_ = false;
};

void print_usage(std::ostream& out)
{
    out << "usage: guiprobe_color_game [options]\n"
           "\n"
           "  --seed <n>         deterministic seed (decimal or 0x...); default: random\n"
           "  --rounds <n>       targets to complete, 0 = endless (default 10)\n"
           "  --width <n>        render width in physical pixels (default 960)\n"
           "  --height <n>       render height in physical pixels (default 640)\n"
           "  --block-size <n>   target square size in physical pixels (default 72)\n"
           "  --margin <n>       minimum margin from view edges (default 32)\n"
           "  --log-dir <path>   directory for events.jsonl, stats.json, summary.txt\n"
           "  --application <s>  GuiProbe application name (default ColorBlockGame)\n"
           "  --no-probe         disable the GuiProbe runtime probe\n"
           "  --dump             print the deterministic target sequence and exit\n"
           "  --help             show this help\n"
           "\n"
           "Seeded runs produce the same target sequence when width, height, block size and margin match.\n";
}

bool parse_options(int argc, char** argv, options& opts, std::string& error)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        auto value = [&](std::string_view& out) -> bool {
            if (i + 1 >= argc)
            {
                error = "missing value for " + std::string(arg);
                return false;
            }
            out = argv[++i];
            return true;
        };

        if (arg == "--help" || arg == "-h")
        {
            opts.help = true;
            continue;
        }
        if (arg == "--no-probe")
        {
            opts.probe = false;
            continue;
        }
        if (arg == "--dump")
        {
            opts.dump = true;
            continue;
        }

        std::string_view text;
        if (arg == "--seed")
        {
            if (!value(text))
                return false;
            if (!parse_u64_value(text, opts.seed))
            {
                error = "invalid --seed: " + std::string(text);
                return false;
            }
            opts.seed_given = true;
            continue;
        }

        int* integer = nullptr;
        if (arg == "--rounds")
            integer = &opts.rounds;
        else if (arg == "--width")
            integer = &opts.width;
        else if (arg == "--height")
            integer = &opts.height;
        else if (arg == "--block-size")
            integer = &opts.block_size;
        else if (arg == "--margin")
            integer = &opts.margin;

        if (integer)
        {
            if (!value(text))
                return false;
            if (!parse_int_value(text, *integer))
            {
                error = "invalid value for " + std::string(arg) + ": " + std::string(text);
                return false;
            }
            continue;
        }

        if (arg == "--log-dir")
        {
            if (!value(text))
                return false;
            opts.log_dir = std::string(text);
            continue;
        }
        if (arg == "--application")
        {
            if (!value(text))
                return false;
            opts.application = std::string(text);
            continue;
        }

        error = "unknown option: " + std::string(arg);
        return false;
    }
    return true;
}

bool validate_options(const options& opts, std::string& error)
{
    if (opts.application.empty())
    {
        error = "--application must not be empty";
        return false;
    }
    if (opts.width < 16 || opts.width > max_view_extent || opts.height < 16 || opts.height > max_view_extent)
    {
        error = "--width and --height must be between 16 and " + std::to_string(max_view_extent);
        return false;
    }
    if (opts.block_size < 4 || opts.block_size > max_view_extent)
    {
        error = "--block-size must be between 4 and " + std::to_string(max_view_extent);
        return false;
    }
    if (opts.margin < 0 || opts.margin > max_view_extent)
    {
        error = "--margin must be between 0 and " + std::to_string(max_view_extent);
        return false;
    }
    if (opts.block_size + 2 * opts.margin > opts.width || opts.block_size + 2 * opts.margin > opts.height)
    {
        error = "block size plus twice the margin must fit inside the view";
        return false;
    }
    if (opts.rounds < 0 || opts.rounds > max_rounds)
    {
        error = "--rounds must be between 0 and " + std::to_string(max_rounds);
        return false;
    }
    if (opts.dump && opts.rounds <= 0)
    {
        error = "--dump requires --rounds greater than 0";
        return false;
    }
    return true;
}

int dump_sequence(const options& opts)
{
    target_source source(opts.seed, opts.block_size, opts.margin);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"game\":\"color_block\",\"seed\":" << json_quote(std::to_string(opts.seed)) << ",\"rounds\":" << opts.rounds
        << ",\"width\":" << opts.width << ",\"height\":" << opts.height << ",\"block_size\":" << opts.block_size
        << ",\"margin\":" << opts.margin << ",\"palette\":" << palette_json() << ",\"targets\":[";
    for (int round = 1; round <= opts.rounds; ++round)
    {
        const target t = source.next(round, opts.width, opts.height);
        if (round > 1)
            out << ',';
        json_line item;
        item.num("round", t.round);
        item.raw("rect", rect_json(t));
        item.raw("rgb", rgb_json(t));
        out << item.finish();
    }
    out << "],\"sequence_hash\":" << json_quote(source.sequence_hash()) << "}";
    std::cout << out.str() << '\n';
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    options opts;
    std::string error;
    if (!parse_options(argc, argv, opts, error))
    {
        std::cerr << error << "\n";
        print_usage(std::cerr);
        return 2;
    }
    if (opts.help)
    {
        print_usage(std::cout);
        return 0;
    }
    if (!validate_options(opts, error))
    {
        std::cerr << error << "\n";
        return 2;
    }
    if (!opts.seed_given)
        opts.seed = random_seed();
    if (opts.dump)
        return dump_sequence(opts);

    try
    {
        const auto now = std::chrono::system_clock::now();
        fs::path directory = opts.log_dir.empty()
                                 ? fs::path("artifacts") / "color_block_game" /
                                       (utc_compact(now) + "_pid" + std::to_string(process_id()) + "_seed" +
                                        std::to_string(opts.seed))
                                 : fs::path(opts.log_dir);

        session_log log;
        if (!log.open(directory, error))
        {
            std::cerr << "failed to open log: " << error << "\n";
            return 1;
        }

        runtime_visualizer visualizer;
        color_block_game game(visualizer, opts, log);
        game.register_callbacks();

        visualizer.set_title("Color Block Game");
        visualizer.set_rect(window_x, window_y, opts.width, opts.height);
        visualizer.set_visible(true);
        if (!visualizer.initialize(runtime_visualizer::surface_mode::window, true))
        {
            json_line line;
            line.str("event", "initialize_failed");
            line.real("t_ms", log.now_ms());
            line.str("message", "visualizer.initialize returned false");
            log.write(line.finish());
            std::cerr << "failed to initialize the visualizer (OpenGL 4.3 Core is required)\n";
            game.finalize();
            log.close();
            return 1;
        }

        game.wait_for_exit();
        visualizer.destroy();
        game.finalize();
        std::cout << game.summary() << std::flush;
        log.close();
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "error: " << exception.what() << "\n";
        return 1;
    }
    catch (...)
    {
        std::cerr << "error: unknown exception\n";
        return 1;
    }
}
