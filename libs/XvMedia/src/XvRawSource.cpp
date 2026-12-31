#include "XvFile.h"
#include "XvMedia/XvSource.h"

#include <XvPixel/XvParallel.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <vector>

namespace xv {

namespace {

class RawSource final : public XvSource {
public:
    bool open(const std::string &path, const XvRawOptions &options, std::string &error)
    {
        m_options = options;
        m_info.path = path;
        m_info.container = "raw";
        m_info.codec = "uncompressed";
        if (!options.format || options.width <= 0 || options.height <= 0 || options.width > 65536 || options.height > 65536) {
            error = "The picture size or format is missing";
            return false;
        }
        m_layout = xvFrameLayout(*options.format, options.width, options.height, options.rows);
        if (!m_layout.size) {
            error = "The row length or number of rows is too small for this picture";
            return false;
        }
        std::error_code failed;
        const auto size = std::filesystem::file_size(toPath(path), failed);
        // Even a file that is in memory takes a while to copy with 4K: large frames are read in parts at the same time
        m_files.resize(m_layout.size >= (size_t(4) << 20) ? 4 : 1);
        for (std::ifstream &file : m_files) {
            file.open(toPath(path), std::ios::binary);
            failed = failed || !file ? std::make_error_code(std::errc::io_error) : failed;
        }
        if (failed) {
            error = "The file cannot be read";
            return false;
        }
        const int64_t available = int64_t(size) - options.offset;
        const int64_t step = int64_t(m_layout.size) + options.gap;
        // The gap after the last frame may be missing
        m_info.frameCount = available < int64_t(m_layout.size) || options.offset < 0 || options.gap < 0 ? 0 : (available + options.gap) / step;
        if (m_info.frameCount < 1) {
            error = "The file is smaller than one frame of this size and format (" + std::to_string(m_layout.size) + " bytes)";
            return false;
        }
        const int64_t rest = available - (m_info.frameCount * step - options.gap);
        if (rest > 0 && rest != options.gap)
            m_info.note = std::to_string(rest) + " bytes remain after the last frame. The size or format may be wrong.";
        m_info.format = options.format;
        m_info.storedAs = options.format->id;
        m_info.width = options.width;
        m_info.height = options.height;
        m_info.frameRate = options.frameRate;
        m_info.color = options.color;
        return true;
    }

    XvPicture read(int64_t frame, std::string &error) override
    {
        if (frame < 0 || frame >= m_info.frameCount) {
            error = "There is no frame " + std::to_string(frame);
            return {};
        }
        m_buffer.resize(m_layout.size);
        const int64_t start = m_options.offset + frame * (int64_t(m_layout.size) + m_options.gap);
        const size_t part = (m_buffer.size() + m_files.size() - 1) / m_files.size();
        std::atomic<size_t> got{0};
        xvParallelFor(int(m_files.size()), 1, [&](int begin, int end) {
            for (int i = begin; i < end; ++i) {
                std::ifstream &file = m_files[size_t(i)];
                const size_t at = size_t(i) * part;
                file.clear();
                file.seekg(std::streamoff(start + int64_t(at)));
                file.read(reinterpret_cast<char *>(m_buffer.data() + at), std::streamsize(std::min(part, m_buffer.size() - at)));
                got += size_t(file.gcount());
            }
        });
        if (got != m_buffer.size()) {
            error = "Frame " + std::to_string(frame) + " cannot be read";
            return {};
        }
        XvPicture picture = xvUnpack(*m_options.format, m_layout, m_info.width, m_info.height, m_buffer.data());
        picture.color = m_info.color;
        return picture;
    }

    std::unique_ptr<XvSource> clone(std::string &error) const override
    {
        auto copy = std::make_unique<RawSource>();
        if (!copy->open(m_info.path, m_options, error))
            return nullptr;
        return copy;
    }

private:
    XvRawOptions m_options;
    XvFrameLayout m_layout;
    std::vector<std::ifstream> m_files;
    std::vector<uint8_t> m_buffer;
};

std::string lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// "1920x1080" -> 1920, 1080 and the rest behind it
std::optional<std::array<int, 2>> sizeIn(std::string_view s)
{
    const size_t x = s.find('x');
    if (x == s.npos || x == 0 || x + 1 >= s.size() || x > 5)
        return {};
    std::array<int, 2> size{};
    for (const char c : s.substr(0, x)) {
        if (!std::isdigit(static_cast<unsigned char>(c)))
            return {};
        size[0] = size[0] * 10 + c - '0';
    }
    size_t digits = 0;
    for (const char c : s.substr(x + 1)) {
        if (!std::isdigit(static_cast<unsigned char>(c)) || ++digits > 5)
            break;
        size[1] = size[1] * 10 + c - '0';
    }
    if (!digits || size[0] < 2 || size[1] < 2)
        return {};
    return size;
}

struct NamedSize {
    const char *name;
    int width, height;
};
constexpr NamedSize NamedSizes[] = {
    {"sqcif", 128, 96},     {"qcif", 176, 144},     {"cif", 352, 288},      {"4cif", 704, 576},     {"16cif", 1408, 1152}, {"qvga", 320, 240},
    {"vga", 640, 480},      {"svga", 800, 600},     {"xga", 1024, 768},     {"wvga", 832, 480},     {"wqvga", 416, 240},   {"ntsc", 720, 480},
    {"pal", 720, 576},      {"360p", 640, 360},     {"480p", 854, 480},     {"576p", 1024, 576},    {"720p", 1280, 720},   {"1080p", 1920, 1080},
    {"1080i", 1920, 1080},  {"1440p", 2560, 1440},  {"2160p", 3840, 2160},  {"4320p", 7680, 4320},  {"uhd", 3840, 2160},   {"4k", 3840, 2160},
    {"8k", 7680, 4320},     {"fhd", 1920, 1080}};

// Words for colours in names. The first one of a value is the one that xvRawNameFor() writes.
template <class T>
struct Word {
    const char *word;
    T value;
};
constexpr Word<XvMatrix> MatrixWords[] = {{"bt2020", XvMatrix::BT2020}, {"rec2020", XvMatrix::BT2020}, {"bt709", XvMatrix::BT709}, {"rec709", XvMatrix::BT709},
                                          {"bt601", XvMatrix::BT601}, {"rec601", XvMatrix::BT601}, {"smpte240m", XvMatrix::SMPTE240M}, {"fcc", XvMatrix::FCC},
                                          {"ycgco", XvMatrix::YCgCo}};
constexpr Word<XvTransfer> TransferWords[] = {{"pq", XvTransfer::PQ}, {"hdr10", XvTransfer::PQ}, {"st2084", XvTransfer::PQ}, {"smpte2084", XvTransfer::PQ},
                                              {"hlg", XvTransfer::HLG}, {"sdr", XvTransfer::BT709}, {"srgb", XvTransfer::SRGB}, {"gamma22", XvTransfer::Gamma22},
                                              {"gamma28", XvTransfer::Gamma28}, {"linear", XvTransfer::Linear}};
constexpr Word<XvPrimaries> PrimariesWords[] = {{"prim709", XvPrimaries::BT709}, {"prim525", XvPrimaries::BT601_525}, {"prim625", XvPrimaries::BT601_625},
                                                {"prim2020", XvPrimaries::BT2020}, {"dcip3", XvPrimaries::DciP3}, {"displayp3", XvPrimaries::DisplayP3},
                                                {"prim470m", XvPrimaries::BT470M}, {"primfilm", XvPrimaries::Film}};
constexpr Word<XvChromaSite> SiteWords[] = {{"sitecenter", XvChromaSite::Center}, {"sitetopleft", XvChromaSite::TopLeft}, {"sitetop", XvChromaSite::Top},
                                            {"sitebottomleft", XvChromaSite::BottomLeft}, {"sitebottom", XvChromaSite::Bottom}};

template <class T, size_t N>
bool readWord(const Word<T> (&words)[N], const std::string &word, T &value)
{
    for (const Word<T> &w : words)
        if (word == w.word) {
            value = w.value;
            return true;
        }
    return false;
}

template <class T, size_t N>
std::string wordFor(const Word<T> (&words)[N], T value)
{
    for (const Word<T> &w : words)
        if (value == w.value)
            return std::string("_") + w.word;
    return {};
}

// Where "1920x1080_25fps_..." begins, which xvRawNameFor() has written; npos if there is no such part
size_t ownPart(const std::string &name)
{
    const auto digit = [&](size_t i) { return std::isdigit(static_cast<unsigned char>(name[i])) != 0; };
    for (size_t end = name.rfind("fps_"); end != name.npos && end > 0; end = name.rfind("fps_", end - 1)) {
        size_t i = end;
        const auto skip = [&](bool point) {
            const size_t from = i;
            while (i > 0 && (digit(i - 1) || (point && name[i - 1] == '.')))
                --i;
            return i < from;
        };
        const auto skipChar = [&](char c) { return i > 0 && name[i - 1] == c ? --i, true : false; };
        if (skip(true) && skipChar('_') && skip(false) && skipChar('x') && skip(false) && (i == 0 || !std::isalnum(static_cast<unsigned char>(name[i - 1]))))
            return i;
    }
    return name.npos;
}

} // namespace

std::unique_ptr<XvSource> xvOpenRaw(const std::string &path, const XvRawOptions &options, std::string &error)
{
    auto source = std::make_unique<RawSource>();
    if (!source->open(path, options, error))
        return nullptr;
    return source;
}

bool xvLooksRaw(const std::string &path)
{
    std::string ext = lower(fromPath(toPath(path).extension()));
    if (ext.empty())
        return false;
    ext.erase(0, 1);
    for (const char *known : {"yuv", "raw", "420", "422", "444", "y"})
        if (ext == known)
            return true;
    return ext != "gray" && xvFindFormat(ext) != nullptr;
}

XvRawGuess xvGuessRaw(const std::string &path)
{
    XvRawGuess g;
    g.options.width = 1920;
    g.options.height = 1080;
    g.options.frameRate = {25, 1};
    std::string name = lower(fromPath(toPath(path).filename()));
    // What the program has written into the name is complete. The words before it are from the name of the video
    // that was exported, which may have had another size, format and colours.
    if (const size_t own = ownPart(name); own != name.npos)
        name.erase(0, own);

    // The longest format name between two separators, since some contain "_" themselves
    const auto separates = [&](size_t i) { return i >= name.size() || !std::isalnum(static_cast<unsigned char>(name[i])); };
    size_t length = 0;
    const auto tryName = [&](const std::string &candidate, const XvFormat &format) {
        if (candidate.size() <= length || std::ranges::all_of(candidate, [](unsigned char c) { return std::isdigit(c); }))
            return;
        for (size_t at = name.find(candidate); at != name.npos; at = name.find(candidate, at + 1))
            if ((at == 0 || separates(at - 1)) && separates(at + candidate.size())) {
                g.options.format = &format;
                g.options.color.range = xvMeansFullRange(candidate) ? XvRange::Full : XvRange::Unknown;
                g.formatKnown = true;
                length = candidate.size();
            }
    };
    for (const XvFormat &f : xvFormats()) {
        tryName(f.id, f);
        for (const std::string &a : f.aliases)
            tryName(a, f);
    }

    std::vector<std::string> words;
    std::string word;
    for (size_t i = 0; i <= name.size(); ++i) {
        // The point of "23.98" does not separate, that of "0001.yuv" does
        const bool inNumber = i > 0 && i + 1 < name.size() && name[i] == '.' && std::isdigit(static_cast<unsigned char>(name[i - 1]))
            && std::isdigit(static_cast<unsigned char>(name[i + 1]));
        if (i < name.size() && (std::isalnum(static_cast<unsigned char>(name[i])) || inNumber)) {
            word += name[i];
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }

    int depth = 0;
    std::string sampling;
    XvColorInfo &color = g.options.color;
    bool rateKnown = false;
    const auto setRate = [&](double fps) {
        if (fps >= 1 && fps <= 1000) {
            g.options.frameRate = xvFrameRate(fps);
            rateKnown = true;
        }
    };
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string &w = words[i];
        if (const auto size = sizeIn(w); size && !g.sizeKnown) {
            g.options.width = (*size)[0];
            g.options.height = (*size)[1];
            g.sizeKnown = true;
            const std::string rest = w.substr(std::to_string((*size)[0]).size() + 1 + std::to_string((*size)[1]).size());
            if (rest.size() > 1 && rest[0] == 'p') // 1920x1080p50
                setRate(std::atof(rest.c_str() + 1));
            else if (i + 1 < words.size() && !rateKnown) { // crew_704x576_30
                char *end = nullptr;
                const double fps = std::strtod(words[i + 1].c_str(), &end);
                if (!*end && fps >= 10 && fps <= 300)
                    setRate(fps);
            }
            continue;
        }
        for (const NamedSize &n : NamedSizes) {
            const std::string_view known = n.name;
            if (g.sizeKnown || w.compare(0, known.size(), known) != 0)
                continue;
            const std::string rest = w.substr(known.size());
            if (!rest.empty() && (known.back() != 'p' || !std::isdigit(static_cast<unsigned char>(rest[0]))))
                continue;
            g.options.width = n.width;
            g.options.height = n.height;
            g.sizeKnown = true;
            if (!rest.empty()) // 1080p50
                setRate(std::atof(rest.c_str()));
        }
        if (const size_t at = w.find_first_not_of("0123456789."); at != w.npos && at > 0) {
            const std::string unit = w.substr(at);
            const double number = std::atof(w.c_str());
            if (unit == "fps" || unit == "hz")
                setRate(number);
            else if (unit == "nits")
                color.peakNits = number;
            else if (unit == "bit" || unit == "bits" || unit == "b" || unit == "bpp" || unit == "bpc")
                depth = int(number);
        }
        if (w == "420" || w == "422" || w == "444" || w == "400" || w == "440" || w == "411")
            sampling = w;
        else if (readWord(MatrixWords, w, color.matrix)) {
            if (color.matrix == XvMatrix::BT2020)
                color.primaries = XvPrimaries::BT2020;
            else if (color.matrix == XvMatrix::BT709)
                color.primaries = XvPrimaries::BT709;
        } else if (readWord(TransferWords, w, color.transfer) || readWord(PrimariesWords, w, color.primaries) || readWord(SiteWords, w, color.site)) {
        }
        else if (w == "full" || w == "fullrange" || w == "pc")
            color.range = XvRange::Full;
    }
    if (!g.options.format) {
        g.formatKnown = !sampling.empty();
        const XvFormat *base = xvFindFormat(sampling == "400" ? "gray" : "yuv" + (sampling.empty() ? "420" : sampling) + "p");
        g.options.format = base ? base : xvFindFormat("yuv420p");
    }
    if (depth && g.options.format->depth != depth)
        if (const XvFormat *f = xvFormatWithDepth(*g.options.format, depth))
            g.options.format = f;
    return g;
}

std::string xvRawNameFor(int width, int height, XvRational rate, const XvFormat &format, const XvColorInfo &color)
{
    char fps[32];
    std::snprintf(fps, sizeof fps, "%.3f", rate.value());
    std::string number = fps;
    number.erase(number.find_last_not_of('0') + 1);
    if (number.back() == '.')
        number.pop_back();
    std::string s = std::to_string(width) + "x" + std::to_string(height) + "_" + number + "fps_" + format.id;
    // Only what a reader would not assume anyway
    const XvColorInfo c = xvResolveColor(color, width, height);
    if (c.matrix != xvResolveColor({}, width, height).matrix)
        s += wordFor(MatrixWords, c.matrix);
    if (c.transfer != XvTransfer::BT709)
        s += wordFor(TransferWords, c.transfer);
    if (c.primaries != xvResolveColor({.matrix = c.matrix, .transfer = c.transfer}, width, height).primaries)
        s += wordFor(PrimariesWords, c.primaries);
    if (c.site != XvChromaSite::Left && (format.log2ChromaW || format.log2ChromaH))
        s += wordFor(SiteWords, c.site);
    if (c.transfer == XvTransfer::PQ && c.peakNits >= 1)
        s += "_" + std::to_string(std::lround(c.peakNits)) + "nits";
    if (c.range == XvRange::Full)
        s += "_full";
    return s;
}

} // namespace xv
