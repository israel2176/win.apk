// apk_icon_fuzz.cpp -- libFuzzer over winapk::shell::find_icon (windows/shell/apk_icon.cpp), the parser
// Explorer runs inside its own process on any app file a folder shows, a downloaded one too: whatever the
// bytes are it must return, with no read or write outside its data. Built and run by run.sh:
//
//   clang++ -std=c++17 -g -O1 -fsanitize=fuzzer,address,undefined -I windows/shell
//       windows/test/sanitize/apk_icon_fuzz.cpp windows/shell/apk_icon.cpp -lz -o apk-icon-fuzz
//   apk-icon-fuzz <corpus dir> -max_total_time=60
//
// The seeds are the files apk_icon_test.cpp's built-in cases parse (an APK with a density per
// configuration, an alias and an adaptive icon; bundles around it), made with that test's own builders and
// written into <corpus dir> before libFuzzer reads it, so the mutations start inside the manifest, the
// resource table and the zip's directory instead of at their first magic number.

// The test's builders (pool, xml, table, zip, manifest, picture); its main is not this program's.
#define main apk_icon_test_main
#include "../apk_icon_test.cpp"
#undef main

#include <sys/stat.h>

namespace {

std::vector<Bytes> seeds() {
    // As built_in() has them: types 1 mipmap, 2 drawable, 3 color.
    const std::vector<std::string> values = {
        "res/mipmap-mdpi/ic_launcher.png", "res/mipmap-xxhdpi/ic_launcher.png", "res/mipmap-xxxhdpi-fr.png",
        "res/mipmap-anydpi-v26/ic_launcher.xml", "res/drawable-xxhdpi/fg.png", "res/drawable/vector.xml"};
    const std::vector<TypeChunk> types = {
        {1, 0, {{0x03, 0}, {0x01, 0x7f010000}, {0, 0}, {0x03, 5}}},
        {1, 480, {{0x03, 1}, {0, 0}, {0, 0}, {0, 0}}},
        {1, 640, {{0x03, 2}, {0, 0}, {0, 0}, {0, 0}}, 'f' | ('r' << 8)},
        {1, 0xfffe, {{0, 0}, {0, 0}, {0x03, 3}, {0, 0}}},
        {2, 480, {{0x03, 4}}},
        {3, 0, {{0x1d, 0x00336699}}},
    };
    const Bytes arsc = table(values, types);
    const Bytes adaptive = xml({"drawable", "adaptive-icon", "background", "foreground"}, {0x01010199},
                               Tag{1, {}, {Tag{2, {{0, 0x01, 0x7f030000}}, {}}, Tag{3, {{0, 0x01, 0x7f020000}}, {}}}});
    const Bytes vector = xml({"vector"}, {}, Tag{0, {}, {}});
    auto apk = [&](uint32_t icon) {
        return zip({{"AndroidManifest.xml", manifest(icon)},
                    {"resources.arsc", arsc},
                    {values[0], picture("mdpi")},
                    {values[1], picture("xxhdpi")},
                    {values[2], picture("french")},
                    {values[3], adaptive},
                    {values[4], picture("foreground")},
                    {values[5], vector}});
    };
    std::vector<Bytes> out;
    for (uint32_t icon : {0x7f010000u, 0x7f010001u, 0x7f010002u, 0x7f010003u}) out.push_back(apk(icon));
    out.push_back(zip({{"info.json", {}}, {"icon.png", picture("store")}, {"base.apk", apk(0x7f010000)}}));
    out.push_back(zip({{"toc.pb", {}}, {"splits/base-master.apk", apk(0x7f010000)}}));
    out.push_back(zip({{"base.apk", zip({{"AndroidManifest.xml", manifest(0x7f010000)}, {"resources.arsc", arsc}})},
                       {"split_config.xxhdpi.apk", zip({{values[1], picture("split")}})}}));
    // The parts on their own too: a mutation of one reaches its parser without a valid zip around it first.
    out.push_back(manifest(0x7f010000));
    out.push_back(arsc);
    out.push_back(adaptive);
    return out;
}

}  // namespace

// Before libFuzzer reads its corpus: the seeds into the first folder the command names.
extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    for (int i = 1; i < *argc; ++i) {
        const char* dir = (*argv)[i];
        struct stat st {};
        if (dir[0] == '-' || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        int n = 0;
        for (const Bytes& seed : seeds()) {
            std::ofstream f(std::string(dir) + "/seed-" + std::to_string(n++), std::ios::binary);
            f.write(reinterpret_cast<const char*>(seed.data()), static_cast<std::streamsize>(seed.size()));
        }
        break;
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    ApkIcon icon;
    winapk::shell::find_icon(MemorySource(Bytes(data, data + size)), &icon);
    // The parts the thumbnail handler does not reach when the zip around them is refused.
    const Bytes bytes(data, data + size);
    winapk::shell::manifest_package(bytes);
    winapk::shell::manifest_icon(bytes);
    return 0;
}
