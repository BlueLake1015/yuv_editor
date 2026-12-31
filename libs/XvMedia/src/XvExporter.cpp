#include "XvMedia/XvExporter.h"

#include "XvFile.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <future>
#include <numeric>
#include <thread>
#include <vector>

namespace xv {

namespace {

// The colour space tag of YUV4MPEG2, empty if there is none
std::string y4mTag(const XvFormat &f, XvChromaSite site)
{
    const XvFormat *planar = xvPlanarFormat(f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha(), f.depth);
    if (planar != &f)
        return {};
    const std::string deep = f.depth > 8 ? std::to_string(f.depth) : "";
    if (!f.hasChroma())
        return f.depth == 14 || f.hasAlpha() ? "" : "mono" + deep;
    if (f.hasAlpha())
        return f.id == "yuva444p" ? "444alpha" : "";
    const std::string sampling = f.sampling();
    if (sampling == "4:2:0") {
        if (f.depth > 8)
            return "420p" + deep;
        return site == XvChromaSite::Center ? "420jpeg" : site == XvChromaSite::TopLeft ? "420paldv" : "420mpeg2";
    }
    if (sampling == "4:2:2" || sampling == "4:4:4")
        return (sampling == "4:2:2" ? "422" : "444") + (f.depth > 8 ? "p" + deep : "");
    return sampling == "4:1:1" ? "411" : "";
}

// The shape of a pixel after cropping and scaling. Square ones stay square, also if the picture is stretched.
XvRational aspectOf(const XvSourceInfo &info, const XvProcessSettings &s, const XvOutputDescription &out)
{
    const XvRational from = info.pixelAspect;
    if (from.num <= 0 || from.den <= 0 || from.num == from.den)
        return {1, 1};
    const int64_t width = s.crop.isEmpty() ? info.width : std::min(s.crop.width, info.width - std::max(s.crop.x, 0));
    const int64_t height = s.crop.isEmpty() ? info.height : std::min(s.crop.height, info.height - std::max(s.crop.y, 0));
    int64_t num = from.num * width * out.height, den = from.den * height * out.width;
    if (std::llabs(num - den) * 100 < den) // scaled to square pixels, as well as whole numbers allow
        return {1, 1};
    const int64_t common = std::gcd(num, den);
    num /= common, den /= common;
    for (; num > 65535 || den > 65535; num = (num + 1) / 2, den = (den + 1) / 2) { }
    return {int(num), int(den)};
}

bool sameFile(const std::filesystem::path &a, const std::filesystem::path &b)
{
    std::error_code failed;
    return std::filesystem::exists(a, failed) && std::filesystem::exists(b, failed) && std::filesystem::equivalent(a, b, failed);
}

} // namespace

bool xvFitsY4m(const XvFormat &format) { return !y4mTag(format, XvChromaSite::Left).empty(); }

std::string xvFramePath(const std::string &path, int64_t frame)
{
    const std::filesystem::path p = toPath(path);
    char number[32];
    std::snprintf(number, sizeof number, "_%06lld", static_cast<long long>(frame));
    return fromPath(p.parent_path() / toPath(fromPath(p.stem()) + number + fromPath(p.extension())));
}

uint64_t xvExportSize(const XvSourceInfo &info, const XvExportOptions &o)
{
    const XvOutputDescription out = xvDescribeOutput(info.width, info.height, xvOverrideColor(info.color, o.tags), o.settings);
    const XvFormat *format = o.settings.format ? o.settings.format : info.format;
    if (!format || o.last < o.first)
        return 0;
    return xvFrameLayout(*format, out.width, out.height).size * uint64_t(o.last - o.first + 1);
}

XvExportResult xvExport(XvSource &source, const XvExportOptions &o, const std::function<bool(int64_t, int64_t)> &progress)
{
    XvExportResult result;
    const auto fail = [&](std::string text) {
        result.error = std::move(text);
        return result;
    };
    const XvSourceInfo &info = source.info();
    const XvFormat *format = o.settings.format;
    if (!format)
        return fail("No output format is selected");
    if (o.first < 0 || o.last < o.first || o.last >= info.frameCount)
        return fail("The range of frames is outside of the video");
    if (o.kind == XvExportKind::Y4m && !xvFitsY4m(*format))
        return fail("Y4M cannot store " + format->id);
    const bool single = o.kind != XvExportKind::FilePerFrame;
    if (single && sameFile(toPath(o.path), toPath(info.path)))
        return fail("The exported file would replace the video that is open");

    const XvOutputDescription out = xvDescribeOutput(info.width, info.height, xvOverrideColor(info.color, o.tags), o.settings);
    const XvFrameLayout layout = xvFrameLayout(*format, out.width, out.height);
    int64_t total = o.last - o.first + 1;
    std::error_code failed;
    const std::filesystem::path target = toPath(o.path);
    std::filesystem::path directory = std::filesystem::absolute(target, failed).parent_path();
    const auto space = std::filesystem::space(directory, failed);
    if (!failed && space.available < uint64_t(total) * layout.size)
        return fail("There is not enough space on the disk: " + std::to_string((uint64_t(total) * layout.size >> 20) + 1) + " MB are needed");

    // Written under other names until everything is there, so that files that exist already stay as they are until then
    std::vector<std::string> names;
    std::ofstream file;
    const auto openFile = [&](const std::string &name) {
        names.push_back(name);
        file = std::ofstream(toPath(name + ".part"), std::ios::binary | std::ios::trunc);
        return bool(file);
    };
    const auto discard = [&] {
        file.close();
        for (const std::string &name : names)
            std::filesystem::remove(toPath(name + ".part"), failed);
    };
    if (single && !openFile(o.path))
        return fail("The file cannot be written");
    if (o.kind == XvExportKind::Y4m) {
        const XvRational rate = o.frameRate.num > 0 && o.frameRate.den > 0 ? o.frameRate : info.frameRate;
        const XvRational aspect = aspectOf(info, o.settings, out);
        const std::string header = "YUV4MPEG2 W" + std::to_string(out.width) + " H" + std::to_string(out.height) + " F" + std::to_string(rate.num)
            + ":" + std::to_string(rate.den) + " Ip A" + std::to_string(aspect.num) + ":" + std::to_string(aspect.den) + " C" + y4mTag(*format, out.color.site)
            + (out.color.range == XvRange::Full ? " XCOLORRANGE=FULL\n" : " XCOLORRANGE=LIMITED\n");
        file.write(header.data(), std::streamsize(header.size()));
        result.bytes += header.size();
    }

    // Frames are read and written one after the other, but converted at the same time. Only as many are
    // in work as fit into about 1 GB.
    using Bytes = std::vector<uint8_t>;
    const XvProcessor processor(o.settings);
    const size_t frameMemory = std::max<size_t>(layout.size, size_t(info.width) * size_t(info.height) * 3) * 4;
    const size_t parallel = std::clamp<size_t>((size_t(1) << 30) / frameMemory, 1, std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u));
    std::deque<std::future<Bytes>> work;
    int64_t next = o.first;
    while (result.frames < total) {
        while (work.size() < parallel && next < o.first + total && result.error.empty()) {
            std::string error;
            XvPicture picture = source.read(next, error);
            if (!picture.isValid()) {
                if (next > o.first && next >= source.info().frameCount) { // the video is shorter than its packets promised
                    total = next - o.first;
                    break;
                }
                result.error = error.empty() ? "Frame " + std::to_string(next) + " cannot be read" : error;
                break;
            }
            ++next;
            picture.color = xvOverrideColor(picture.color, o.tags);
            work.push_back(std::async(std::launch::async, [&processor, &layout, format, picture = std::move(picture)] {
                Bytes bytes(layout.size);
                xvPack(processor.process(picture), *format, layout, bytes.data());
                return bytes;
            }));
        }
        if (work.empty())
            break;
        const Bytes bytes = work.front().get();
        work.pop_front();
        if (!result.error.empty())
            continue;
        if (!single) {
            const std::string name = xvFramePath(o.path, o.first + result.frames);
            if (sameFile(toPath(name), toPath(info.path))) {
                result.error = "The exported file " + name + " would replace the video that is open";
                continue;
            }
            if (!openFile(name)) {
                result.error = "The file " + name + " cannot be written";
                continue;
            }
        }
        if (o.kind == XvExportKind::Y4m) {
            file.write("FRAME\n", 6);
            result.bytes += 6;
        }
        file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        result.bytes += bytes.size();
        if (!single)
            file.close();
        if (!file) {
            result.error = "Writing failed. Is the disk full?";
            continue;
        }
        ++result.frames;
        if (progress && !progress(result.frames, total)) {
            result.canceled = true;
            result.error = "Canceled";
        }
    }
    if (result.error.empty()) {
        if (single)
            file.close();
        failed.clear();
        for (size_t i = 0; i < names.size() && file && !failed; ++i)
            std::filesystem::rename(toPath(names[i] + ".part"), toPath(names[i]), failed);
        if (!file || failed)
            result.error = "The file cannot be written" + (failed ? ": " + failed.message() : std::string());
    }
    if (!result.error.empty()) {
        discard();
        return result;
    }
    result.ok = true;
    return result;
}

} // namespace xv
