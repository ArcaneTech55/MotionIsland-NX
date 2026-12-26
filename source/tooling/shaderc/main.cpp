// shaderc_nx: compiles the renderer's WGSL modules to the console's shader cache records on the PC, with the same
// Tint, post-pass and uam as the NRO (switch/deko/backend_pipelines.cpp kd::compile), one record pair per entry point.
//   shaderc_nx compile <out.bin> <gx config version> <wgsl dir> [part parts]
//   shaderc_nx check <cache.bin> <gx config version> <wgsl dir>     compares the bytes with a console's own cache
//   shaderc_nx text <file.wgsl>                                     prints the fragment stage's GLSL and its size
//   shaderc_nx glsl <file.glsl> <out.dksh> [vert]                   compiles one of the renderer's own GLSL shaders
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include "dksh_file.h"
#include "shader_translate.h"
#include "uam_api.h"
#include "xxhash.h"
namespace fs = std::filesystem;
using namespace swdk;
static std::vector<uint8_t> bytes(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string mode = argv[1];
    translate_init();
    uam::init(true);
    const std::pair<const char*, ShaderStage> entries[] = {{"vs_main", ShaderStage::Vertex}, {"fs_main", ShaderStage::Fragment}};
    if (mode == "text") {
        const auto b = bytes(argv[2]);
        auto r = wgsl_to_glsl({b.begin(), b.end()}, "fs_main", ShaderStage::Fragment, BindingScheme::Sequential);
        if (!r.ok) { fprintf(stderr, "%s\n", r.error.c_str()); return 1; }
        printf("%s\n", r.glsl.c_str()); fflush(stdout);
        auto c = uam::compile(uam::Stage::Fragment, r.glsl.c_str());
        printf("// %zu bytes of DKSH %s\n", c.dksh.size(), c.log.c_str());
        return c.ok ? 0 : 1;
    }
    if (mode == "glsl") {
        if (argc < 4) return 2;
        const auto b = bytes(argv[2]);
        auto c = uam::compile(argc > 4 ? uam::Stage::Vertex : uam::Stage::Fragment, std::string(b.begin(), b.end()).c_str());
        if (!c.ok) { fprintf(stderr, "%s\n", c.log.c_str()); return 1; }
        std::ofstream(argv[3], std::ios::binary).write((const char*)c.dksh.data(), c.dksh.size());
        printf("%zu bytes\n", c.dksh.size());
        return 0;
    }
    if (argc < 5) return 2;
    const uint64_t id = dksh_compiler_id(uint32_t(atoi(argv[3])));
    const size_t part = argc > 6 ? atoi(argv[5]) : 0, parts = argc > 6 ? atoi(argv[6]) : 1;
    std::vector<fs::path> files;
    for (auto& e : fs::directory_iterator(argv[4])) if (e.path().extension() == ".wgsl") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    DkshFile ref; std::map<std::string, const DkshNamedRecord*> named; std::map<std::pair<int, uint64_t>, const DkshShaderRecord*> shaders;
    if (mode == "check") {
        std::string err; if (!read_dksh_file(bytes(argv[2]), &ref, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (auto& n : ref.named) named[n.name] = &n;
        for (auto& s : ref.shaders) shaders[{int(s.stage), s.glslHash}] = &s;
        printf("compiler id %016llx, this tool's %016llx\n", (unsigned long long)ref.compilerId, (unsigned long long)id);
    }
    std::vector<uint8_t> out = dksh_file_header(id); std::map<std::pair<int, uint64_t>, bool> done;
    size_t same = 0, differ = 0, absent = 0, failed = 0, n = 0;
    for (size_t i = part; i < files.size(); i += parts) {
        const auto b = bytes(files[i]); const std::string src(b.begin(), b.end());
        for (auto& [entry, stage] : entries) {
            const std::string key = std::to_string(XXH3_64bits(src.data(), src.size())) + ":" + std::to_string(unsigned(stage)) + ":" + entry;
            const DkshNamedRecord* n0 = nullptr;
            if (mode == "check") { auto it = named.find(key); if (it == named.end()) { absent++; continue; } n0 = it->second; }
            auto r = wgsl_to_glsl(src, entry, stage, BindingScheme::Sequential);
            if (!r.ok) { fprintf(stderr, "%s %s: %s\n", files[i].string().c_str(), entry, r.error.c_str()); failed++; continue; }
            const uint64_t h = glsl_hash(r.glsl);
            if (mode == "compile" && done[{int(stage), h}]) { append_stage_record(&out, DkshNamedRecord{stage, key, h, r.bindings}); n++; continue; }
            auto c = uam::compile(uam::Stage(int(stage)), r.glsl.c_str());
            if (!c.ok || c.dksh.empty()) { fprintf(stderr, "uam: %s %s: %s\n", files[i].string().c_str(), entry, c.log.c_str()); failed++; continue; }
            if (mode == "check") {
                auto s = shaders.find({int(stage), h});
                const bool eq = n0->glslHash == h && s != shaders.end() && s->second->dksh == c.dksh;
                (eq ? same : differ)++;
                if (!eq) {
                    size_t words = 0;
                    if (s != shaders.end() && s->second->dksh.size() == c.dksh.size())
                        for (size_t k = 0; k < c.dksh.size(); k++) words += s->second->dksh[k] != c.dksh[k];
                    printf("differs: %s %s text %s, %zu bytes here, %zu there, %zu bytes changed\n", files[i].filename().string().c_str(), entry,
                           n0->glslHash == h ? "same" : "DIFFERENT", c.dksh.size(), s != shaders.end() ? s->second->dksh.size() : 0, words);
                    const std::string base = std::string(argv[4]) + "/" + files[i].stem().string() + "." + entry;
                    std::ofstream(base + ".pc", std::ios::binary).write((const char*)c.dksh.data(), c.dksh.size());
                    if (s != shaders.end()) std::ofstream(base + ".nx", std::ios::binary).write((const char*)s->second->dksh.data(), s->second->dksh.size());
                }
                continue;
            }
            done[{int(stage), h}] = true;
            append_record(&out, DkshShaderRecord{stage, h, c.dksh}); append_stage_record(&out, DkshNamedRecord{stage, key, h, r.bindings}); n++;
        }
    }
    if (mode == "check") printf("same bytes %zu, different %zu, not in the cache %zu, failed %zu\n", same, differ, absent, failed);
    else { std::ofstream(argv[2], std::ios::binary).write((const char*)out.data(), out.size()); printf("%zu stages, %zu failed, %zu bytes\n", n, failed, out.size()); }
    return failed || differ ? 1 : 0;
}
