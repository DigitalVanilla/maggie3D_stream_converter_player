#include "core/MaggieStreamConverter.h"

#include <algorithm>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace
{
constexpr std::uint32_t kMinTextureWidth = 32;
constexpr std::uint32_t kMaxTextureWidth = 1024;
constexpr std::uint32_t kMinTextureExponent = 5;
constexpr std::uint32_t kMaxTextureExponent = 10;

void PrintUsage(const char *program_name)
{
    std::cout
        << kMaggieStreamConverterName << " " << kMaggieStreamConverterVersion << "\n"
        << "\n"
        << "Usage:\n"
        << "  " << program_name << " <obj-frame-dir-or-pattern> [output.mpt] [options]\n"
        << "  " << program_name << " --interactive\n"
        << "\n"
        << "Options:\n"
        << "  -o, --output <file>          Output .mpt path\n"
        << "  -t, --texture <file.dds>     Optional square DXT1 DDS texture\n"
        << "  -s, --texture-size <value>   Width or Maggie exponent, e.g. 512 or 9\n"
        << "  -f, --time-per-frame <ticks> Animation 50 Hz ticks per frame (default: 2)\n"
        << "  -n, --max-frames <count>     Convert at most this many sorted OBJ frames\n"
        << "  -q, --quiet                  Print only errors\n"
        << "  -h, --help                   Show this help\n"
        << "  --version                    Show version\n"
        << "\n"
        << "DDS size is inferred unless --texture-size is supplied. Without a DDS,\n"
        << "a checker DXT1 fallback is embedded, defaulting to 512x512.\n"
        << "Texture sizes must be square powers of two from 32x32 to 1024x1024.\n";
}

void PrintVersion()
{
    std::cout << kMaggieStreamConverterName << " " << kMaggieStreamConverterVersion << "\n";
}

bool ParseUInt(const std::string &text, std::uint32_t &value)
{
    char *end = nullptr;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);

    if (text.empty() || end == nullptr || *end != '\0' ||
        parsed == 0 || parsed > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    value = static_cast<std::uint32_t>(parsed);
    return true;
}

bool IsPowerOfTwo(std::uint32_t value)
{
    return value != 0 && (value & (value - 1U)) == 0;
}

std::uint32_t TextureWidthFromValue(std::uint32_t value)
{
    if (value >= kMinTextureExponent && value <= kMaxTextureExponent) {
        return 1U << value;
    }
    return value;
}

bool ParseTextureWidth(const std::string &text, std::uint32_t &texture_width)
{
    std::uint32_t value = 0;

    if (!ParseUInt(text, value)) {
        return false;
    }

    value = TextureWidthFromValue(value);
    if (!IsPowerOfTwo(value) || value < kMinTextureWidth || value > kMaxTextureWidth) {
        return false;
    }

    texture_width = value;
    return true;
}

std::string ReadLineWithDefault(const std::string &prompt, const std::string &default_value)
{
    std::string line;

    std::cout << prompt;
    if (!default_value.empty()) {
        std::cout << " [" << default_value << "]";
    }
    std::cout << ": ";
    std::getline(std::cin, line);

    if (line.empty()) {
        return default_value;
    }
    return line;
}

bool ReadInteractiveOptions(MaggieStreamConvertOptions &options)
{
    std::cout << "Maggie Stream Converter\n\n";

    const std::string input_path = ReadLineWithDefault("OBJ frame folder or pattern", "");
    if (input_path.empty()) {
        std::cerr << "No input folder or pattern supplied.\n";
        return false;
    }

    options.input_path = input_path;

    const std::filesystem::path default_output = MaggieDefaultOutputPath(options.input_path);
    const std::string output_path = ReadLineWithDefault("Output .mpt", default_output.string());
    options.output_path = output_path;

    const std::string texture_path = ReadLineWithDefault("Texture DDS, blank for procedural fallback", "");
    if (!texture_path.empty()) {
        options.texture_path = texture_path;
    }

    const std::string texture_size = ReadLineWithDefault(
        "Texture size override, blank to infer/default",
        "");
    if (!texture_size.empty()) {
        if (!ParseTextureWidth(texture_size, options.texture_width)) {
            std::cerr << "Invalid texture size: " << texture_size << "\n";
            return false;
        }
    }

    const std::string frame_ticks = ReadLineWithDefault("Ticks per frame", "2");
    if (!ParseUInt(frame_ticks, options.time_per_frame)) {
        std::cerr << "Invalid ticks per frame: " << frame_ticks << "\n";
        return false;
    }

    const std::string max_frames = ReadLineWithDefault("Max frames, blank for all", "");
    if (!max_frames.empty()) {
        if (!ParseUInt(max_frames, options.max_frames) || options.max_frames < 2) {
            std::cerr << "Invalid max frames: " << max_frames << "\n";
            return false;
        }
    }

    return true;
}

bool ParseArgs(int argc, char *argv[], MaggieStreamConvertOptions &options)
{
    std::vector<std::string> positional;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            PrintUsage(argv[0]);
            return false;
        }
        if (arg == "--version") {
            PrintVersion();
            return false;
        }
        if (arg == "--interactive") {
            return ReadInteractiveOptions(options);
        }
        if (arg == "-q" || arg == "--quiet") {
            options.verbose = false;
            continue;
        }
        if (arg == "-o" || arg == "--output") {
            if (++i >= argc) {
                std::cerr << arg << " needs a file path.\n";
                return false;
            }
            options.output_path = argv[i];
            continue;
        }
        if (arg == "-t" || arg == "--texture") {
            if (++i >= argc) {
                std::cerr << arg << " needs a DDS path.\n";
                return false;
            }
            options.texture_path = argv[i];
            continue;
        }
        if (arg == "-s" || arg == "--texture-size") {
            if (++i >= argc) {
                std::cerr << arg << " needs a width or Maggie exponent.\n";
                return false;
            }
            if (!ParseTextureWidth(argv[i], options.texture_width)) {
                std::cerr << "Invalid texture size: " << argv[i] << "\n";
                return false;
            }
            continue;
        }
        if (arg == "-f" || arg == "--time-per-frame") {
            if (++i >= argc) {
                std::cerr << arg << " needs a tick count.\n";
                return false;
            }
            if (!ParseUInt(argv[i], options.time_per_frame)) {
                std::cerr << "Invalid ticks per frame: " << argv[i] << "\n";
                return false;
            }
            continue;
        }
        if (arg == "-n" || arg == "--max-frames") {
            if (++i >= argc) {
                std::cerr << arg << " needs a frame count.\n";
                return false;
            }
            if (!ParseUInt(argv[i], options.max_frames) || options.max_frames < 2) {
                std::cerr << "Invalid max frames: " << argv[i] << "\n";
                return false;
            }
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }

        positional.push_back(arg);
    }

    if (positional.empty()) {
        PrintUsage(argv[0]);
        return false;
    }
    if (positional.size() > 2) {
        std::cerr << "Too many positional arguments.\n";
        return false;
    }

    options.input_path = positional[0];
    if (positional.size() == 2) {
        options.output_path = positional[1];
    }

    return true;
}

bool IsInfoRequest(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help" || arg == "--version") {
            return true;
        }
    }
    return false;
}

std::string TextureSummary(const MaggieStreamConvertStats &stats)
{
    if (stats.used_dds_texture && stats.added_procedural_mip_fallback) {
        return "DDS top level plus procedural fallback mips";
    }
    if (stats.used_dds_texture) {
        return "DDS mip chain";
    }
    if (stats.used_procedural_texture) {
        return "generated procedural fallback texture (checkerboard by default)";
    }
    return "none";
}

class TerminalProgressBar
{
public:
    void Show(const MaggieStreamProgress &progress)
    {
        constexpr std::uint32_t kBarWidth = 10;
        const std::uint32_t total = progress.total == 0 ? 100 : progress.total;
        const std::uint32_t current = std::min(progress.current, total);
        const std::uint32_t percent = (current * 100U) / total;
        const std::uint32_t filled = std::min<std::uint32_t>(kBarWidth, percent / 10U);
        std::ostringstream line;

        line << '\r' << '[';
        for (std::uint32_t index = 0; index < kBarWidth; ++index) {
            line << (index < filled ? '=' : '-');
        }
        line << "] " << std::setw(3) << percent << "% " << progress.label;

        std::string text = line.str();
        if (text.size() < last_line_length_) {
            text.append(last_line_length_ - text.size(), ' ');
        }

        std::cout << text << std::flush;
        last_line_length_ = text.size();
        active_ = progress.label != "Done";

        if (!active_) {
            std::cout << '\n';
            last_line_length_ = 0;
        }
    }

    void FinishLine()
    {
        if (active_) {
            std::cout << '\n';
            active_ = false;
            last_line_length_ = 0;
        }
    }

private:
    std::size_t last_line_length_ = 0;
    bool active_ = false;
};
}

int main(int argc, char *argv[])
{
    MaggieStreamConvertOptions options;
    MaggieStreamConvertStats stats;
    std::string error_message;
    TerminalProgressBar progress_bar;

    if (!ParseArgs(argc, argv, options)) {
        return (argc == 1 || IsInfoRequest(argc, argv)) ? 0 : 1;
    }

    if (options.verbose) {
        options.progress = [&progress_bar](const MaggieStreamProgress &progress) {
            progress_bar.Show(progress);
        };
    }

    if (!MaggieConvertStream(options, stats, error_message)) {
        progress_bar.FinishLine();
        std::cerr << "Conversion failed: " << error_message << "\n";
        return 1;
    }
    progress_bar.FinishLine();

    if (options.verbose) {
        const std::filesystem::path output_path =
            options.output_path.empty() ? MaggieDefaultOutputPath(options.input_path) : options.output_path;

        std::cout
            << "Wrote " << output_path.string() << "\n"
            << "  frames:   " << stats.frame_count << "\n"
            << "  vertices: " << stats.vertex_count << "\n"
            << "  indices:  " << stats.index_count << "\n"
            << "  tex size: " << stats.texture_width << "x" << stats.texture_width << "\n"
            << "  texture:  " << TextureSummary(stats) << "\n"
            << "  bytes:    " << stats.output_bytes << "\n";
    }

    return 0;
}
