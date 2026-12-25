// Stands in for the Wine worker so the client can be tested without Wine.
// argv[1] selects a behaviour.
#include "bridge/protocol.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unistd.h>

using namespace lv::bridge;

static void sendRaw(const void* p, size_t n) { if (n && fwrite(p, 1, n, stdout) != n) _exit(9); }
static void send(Msg t, uint32_t id, const Bytes& b) {
    Header h = makeHeader(t, id, b.size());
    sendRaw(&h, sizeof h); sendRaw(b.data(), b.size());
    fflush(stdout);
}
static void sendError(uint32_t id, const std::string& m) { Writer w; w.str(m); send(Msg::Error, id, w.data); }

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "gain";
    if (mode == "exit") return 1;
    if (mode == "hang-start") for (;;) pause();

    Bytes preset(20, 7);
    uint32_t configureId = 0, heldId = 0;
    int processed = 0, readsLeft = 0;
    Header h;
    while (fread(&h, sizeof h, 1, stdin) == 1) {
        checkHeader(h);
        Bytes b(h.size);
        if (h.size && fread(b.data(), 1, h.size, stdin) != h.size) return 2;
        try {
            Reader r(b);
            Writer w;
            switch (Msg(h.type)) {
            case Msg::Hello:
                w.u32(mode == "old-version" ? 1 : kVersion); w.u32(64); w.str("fake-worker");
                send(Msg::Hello, h.id, w.data);
                break;
            case Msg::ListDsps:
                w.u32(1); w.raw(preset.data(), kGuidSize); w.str("Fake " + r.str()); w.u32(1); w.blob(preset);
                send(Msg::DspList, h.id, w.data);
                break;
            case Msg::SetChain: {
                uint32_t n = r.count(8);
                while (n--) { r.str(); preset = r.blob(); }
                r.end();
                send(Msg::Ok, h.id, {});
                break;
            }
            case Msg::Process: {
                ++processed;
                r.u32();
                auto chunks = r.chunks();
                r.end();
                if (mode == "crash" && processed == 3) abort();
                if (mode == "hang" && processed == 3) for (;;) pause();
                if (mode == "garbage") { sendRaw("this is not a frame at all!!", 28); fflush(stdout); break; }
                if (mode == "oversized") { Header o{kMagic, uint32_t(Msg::Audio), h.id, 0xFFFFFFFF}; sendRaw(&o, sizeof o); fflush(stdout); break; }
                if (mode == "truncated") { w.f64(0); w.u32(1); w.u32(44100); send(Msg::Audio, h.id, w.data); break; }
                if (mode == "refuse") { sendError(h.id, "component refused"); break; }
                for (auto& c : chunks) {
                    if (mode == "halve-rate") {
                        std::vector<double> half;
                        for (size_t f = 0; f < c.frames(); f += 2)
                            for (uint32_t ch = 0; ch < c.channels; ++ch) half.push_back(c.samples[f * c.channels + ch]);
                        c.samples = half; c.rate /= 2;
                    } else for (auto& s : c.samples) s *= 0.5;
                }
                w.f64(0.125); w.chunks(chunks);
                send(Msg::Audio, h.id, w.data);
                // The "dialog" closes after two more blocks have been played.
                if (configureId && processed >= 2) {
                    Writer p; p.u32(0); p.blob(preset);
                    send(Msg::Preset, configureId, p.data);
                    configureId = 0;
                }
                break;
            }
            case Msg::Reset: send(Msg::Ok, h.id, {}); break;
            case Msg::GetPreset: w.u32(r.u32()); w.blob(preset); send(Msg::Preset, h.id, w.data); break;
            case Msg::SetPreset: r.u32(); preset = r.blob(); send(Msg::Ok, h.id, {}); break;
            case Msg::Configure:
                configureId = h.id; processed = 0;
                preset.assign(20, 42);
                w.u32(0); w.blob(preset);
                send(Msg::PresetChanged, 0, w.data);
                break;
            case Msg::ListInputs:
                w.u32(1); w.raw(preset.data(), kGuidSize); w.str("Fake " + r.str()); w.u32(1); w.str("*.FAKE");
                send(Msg::InputList, h.id, w.data);
                break;
            case Msg::ListSettings: w.u32(1); w.str("Fake page"); send(Msg::SettingsList, h.id, w.data); break;
            case Msg::OpenSettings:
                r.str();
                w.u32(r.str() == "foo_fake settings");
                if (std::getenv("LUVAR_FAKE_HOLD")) { heldId = h.id; break; } // until it is raised
                send(Msg::SettingsClosed, h.id, w.data);
                break;
            case Msg::RaiseWindow:
                if (!heldId) { sendError(h.id, "no settings are open"); break; }
                send(Msg::Ok, h.id, {});
                if (heldId) { w.u32(0); send(Msg::SettingsClosed, heldId, w.data); heldId = 0; }
                break;
            case Msg::OpenInput: {
                r.str();
                std::string file = r.str();
                uint32_t subsong = r.u32();
                r.u32(); r.end();
                if (file == "missing") { sendError(h.id, "Object not found"); break; }
                w.u32(7); w.u32(3); w.u32(1); w.f64(2.5);
                for (double v : {-6.5, double(NAN), 0.5, double(NAN)}) w.f64(v);
                w.u32(1); w.str("codec"); w.str("Fake");
                w.u32(2); w.str("artist"); w.str("A"); w.str("artist"); w.str("B" + std::to_string(subsong));
                readsLeft = file.find("long.fake") != file.npos ? 200 : 2; // long enough to look at while it plays
                send(Msg::InputOpened, h.id, w.data);
                break;
            }
            case Msg::ReadInput:
                if (r.u32() != 7) { sendError(h.id, "no such open file"); break; }
                w.f64(0);
                w.chunks(readsLeft-- > 0 ? std::vector<Chunk>{{44100, 1, 4, std::vector<double>(r.u32(), 0.25)}} : std::vector<Chunk>{});
                send(Msg::Audio, h.id, w.data);
                break;
            case Msg::SeekInput: r.u32(); readsLeft = r.f64() < 1 ? 2 : 1; send(Msg::Ok, h.id, {}); break;
            case Msg::CloseInput: send(Msg::Ok, h.id, {}); break;
            case Msg::Quit: return 0;
            default: sendError(h.id, "unknown message");
            }
        } catch (const ProtocolError& e) { sendError(h.id, e.what()); }
    }
}
