#include "Bot.hpp"
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <gdr/gdr.hpp>

namespace delta {
    State& State::get() {
        static State state;
        return state;
    }

    void State::load() {
        auto m = Mod::get();
        speedOn = m->getSavedValue<bool>("speed-on", false);
        tpsOn = m->getSavedValue<bool>("tps-on", false);
        hitboxes = m->getSavedValue<bool>("hitboxes", false);
        clicks = m->getSavedValue<bool>("clicks", false);
        safeMode = m->getSavedValue<bool>("safe-mode", true);
        cbf = m->getSavedValue<bool>("cbf", false);
        speed = std::clamp(m->getSavedValue<double>("speed", 1.0), 0.05, 10.0);
        tps = std::clamp(m->getSavedValue<double>("tps", 480.0), 240.0, 1000.0);
        volume = std::clamp(m->getSavedValue<double>("volume", 1.0), 0.0, 2.0);
        // noclip and frame stepper intentionally start off every launch
    }

    void State::save() const {
        auto m = Mod::get();
        m->setSavedValue("speed-on", speedOn);
        m->setSavedValue("tps-on", tpsOn);
        m->setSavedValue("hitboxes", hitboxes);
        m->setSavedValue("clicks", clicks);
        m->setSavedValue("safe-mode", safeMode);
        m->setSavedValue("cbf", cbf);
        m->setSavedValue("speed", speed);
        m->setSavedValue("tps", tps);
        m->setSavedValue("volume", volume);
    }

    // ---------------------------------------------------------------- formats

    struct GDRMacro : gdr::Replay<GDRMacro> {
        GDRMacro() : Replay("Delta Bot", 1) {}
    };

    static void putVar(std::vector<uint8_t>& out, uint64_t v) {
        do {
            uint8_t byte = v & 0x7f;
            v >>= 7;
            out.push_back(byte | (v ? 0x80 : 0));
        } while (v);
    }

    static bool getVar(std::vector<uint8_t> const& in, size_t& pos, uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 64 && pos < in.size(); shift += 7) {
            uint8_t byte = in[pos++];
            v |= uint64_t(byte & 0x7f) << shift;
            if (!(byte & 0x80)) return true;
        }
        return false;
    }

    // "DBOT", version, flags, tps*1000, level id, name, count, inputs
    // each input: (frame delta << 4) | (button << 2) | (player2 << 1) | down
    // version 2 is used for CBF macros: every input is followed by its sub-tick position
    static std::vector<uint8_t> encode(Macro const& m) {
        std::vector<uint8_t> out = { 'D', 'B', 'O', 'T', uint8_t(m.cbf ? 2 : 1), uint8_t(m.platformer) };
        putVar(out, static_cast<uint64_t>(std::llround(m.tps * 1000.0)));
        putVar(out, m.levelID);
        putVar(out, m.levelName.size());
        out.insert(out.end(), m.levelName.begin(), m.levelName.end());
        putVar(out, m.inputs.size());
        uint64_t last = 0;
        for (auto const& i : m.inputs) {
            putVar(out, ((i.frame - last) << 4) | (i.button << 2) | (i.player2 << 1) | int(i.down));
            if (m.cbf) putVar(out, i.sub);
            last = i.frame;
        }
        return out;
    }

    static Result<Macro> decode(std::vector<uint8_t> const& in) {
        if (in.size() < 6 || std::string_view(reinterpret_cast<char const*>(in.data()), 4) != "DBOT")
            return Err("Not a .deltabot file");
        if (in[4] != 1 && in[4] != 2) return Err("Unsupported .deltabot version");
        Macro m;
        m.platformer = in[5] & 1;
        m.cbf = in[4] == 2;
        size_t pos = 6;
        uint64_t tps, id, len, count;
        if (!getVar(in, pos, tps) || !getVar(in, pos, id) || !getVar(in, pos, len) || len > in.size() - pos)
            return Err("Corrupted header");
        m.tps = tps / 1000.0;
        m.levelID = static_cast<uint32_t>(id);
        m.levelName.assign(in.begin() + pos, in.begin() + pos + len);
        pos += len;
        if (!getVar(in, pos, count) || count > in.size() - pos) return Err("Corrupted input count");
        m.inputs.reserve(count);
        uint64_t frame = 0;
        for (uint64_t n = 0; n < count; n++) {
            uint64_t v;
            if (!getVar(in, pos, v)) return Err("File is truncated");
            frame += v >> 4;
            uint64_t part = 0;
            if (m.cbf && (!getVar(in, pos, part) || part > 0xffff)) return Err("Bad CBF timing data");
            m.inputs.push_back({ frame, uint8_t((v >> 2) & 3), bool(v & 2), bool(v & 1), uint16_t(part) });
        }
        return Ok(std::move(m));
    }

    // ---------------------------------------------------------------- JSON
    // the common .gdr.json layout, so other bots can read it

    static std::vector<uint8_t> encodeJson(Macro const& m) {
        auto inputs = matjson::Value::array();
        for (auto const& i : m.inputs) {
            inputs.push(matjson::makeObject({
                { "frame", i.frame }, { "btn", int(i.button) }, { "2p", i.player2 }, { "down", i.down }
            }));
        }
        auto root = matjson::makeObject({
            { "gameVersion", 2.2091 },
            { "version", 1.0 },
            { "author", std::string(GJAccountManager::get()->m_username) },
            { "description", "" },
            { "duration", m.inputs.back().frame / m.tps },
            { "framerate", m.tps },
            { "seed", 0 },
            { "coins", 0 },
            { "ldm", false },
            { "bot", matjson::makeObject({ { "name", "Delta Bot" }, { "version", "1.2.0" } }) },
            { "level", matjson::makeObject({ { "id", m.levelID }, { "name", m.levelName } }) },
        });
        root["inputs"] = std::move(inputs);
        auto text = root.dump(matjson::NO_INDENTATION);
        return { text.begin(), text.end() };
    }

    static Result<Macro> decodeJson(std::vector<uint8_t> const& data) {
        auto parsed = matjson::parse(std::string(data.begin(), data.end()));
        if (!parsed) return Err("Invalid JSON");
        auto root = std::move(parsed).unwrap();
        if (!root["inputs"].isArray()) return Err("JSON has no inputs list");

        Macro m;
        m.tps = root["framerate"].asDouble().unwrapOr(240.0);
        m.levelID = static_cast<uint32_t>(root["level"]["id"].asInt().unwrapOr(0));
        m.levelName = root["level"]["name"].asString().unwrapOr("");
        for (auto const& entry : root["inputs"]) {
            auto frame = entry["frame"].asInt();
            auto down = entry["down"].asBool();
            auto button = entry["btn"].asInt().unwrapOr(1);
            if (!frame || !down || frame.unwrap() < 0 || button < 1 || button > 3)
                return Err("JSON has a bad input entry");
            m.platformer |= button != 1;
            m.inputs.push_back({
                static_cast<uint64_t>(frame.unwrap()), static_cast<uint8_t>(button),
                entry["2p"].asBool().unwrapOr(false), down.unwrap()
            });
        }
        std::stable_sort(m.inputs.begin(), m.inputs.end(), [](Input const& a, Input const& b) {
            return a.frame < b.frame;
        });
        return Ok(std::move(m));
    }

    // ---------------------------------------------------------------- files

    asp::fs::Path macroDir() {
        auto dir = Mod::get()->getSaveDir().join("macros");
        (void)utils::file::createDirectoryAll(dir);
        return dir;
    }

    static std::string lowerExt(asp::fs::Path const& p) {
        auto ext = p.extension(); // without the dot
        return ext ? "." + utils::string::toLower(std::string(*ext)) : std::string();
    }

    std::vector<asp::fs::Path> listMacros() {
        std::vector<asp::fs::Path> out;
        for (auto const& path : utils::file::readDirectory(macroDir()).unwrapOrDefault()) {
            auto ext = lowerExt(path);
            if (ext == ".deltabot" || ext == ".gdr2" || ext == ".json") out.push_back(path);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    Result<> saveMacro(std::string const& rawName, Format format) {
        auto& s = State::get();
        if (s.macro.inputs.empty()) return Err("Nothing recorded yet");
        if (format != Format::DeltaBot && s.macro.cbf) return Err("CBF macros can only be saved as .deltabot");

        std::string name;
        for (unsigned char c : rawName) {
            if (c >= 32 && std::string_view("<>:\"/\\|?*").find(c) == std::string_view::npos) name += char(c);
        }
        if (name.empty()) name = "macro";
        name += format == Format::GDR2 ? ".gdr2" : format == Format::Json ? ".gdr.json" : ".deltabot";
        auto path = macroDir().join(name);

        std::vector<uint8_t> data;
        if (format == Format::GDR2) {
            GDRMacro r;
            auto const& m = s.macro;
            r.author = std::string(GJAccountManager::get()->m_username);
            r.gameVersion = 22091;
            r.framerate = m.tps;
            r.platformer = m.platformer;
            r.levelInfo.id = m.levelID;
            r.levelInfo.name = m.levelName;
            r.duration = m.inputs.back().frame / m.tps;
            for (auto const& i : m.inputs) r.inputs.emplace_back(i.frame, i.button, i.player2, i.down);
            auto res = r.exportData();
            if (res.isErr()) return Err(res.unwrapErr());
            data = std::move(res).unwrap();
        }
        else data = format == Format::Json ? encodeJson(s.macro) : encode(s.macro);

        GEODE_UNWRAP(utils::file::writeBinary(path, data));
        return Ok();
    }

    Result<> loadMacro(asp::fs::Path const& path) {
        auto read = utils::file::readBinary(path);
        if (!read) return Err("Could not read the file");
        std::vector<uint8_t> data = std::move(read).unwrap();

        Macro m;
        if (lowerExt(path) == ".gdr2") {
            // libGDR does not bounds check every field, so reject obvious junk first
            if (data.size() < 8 || data[0] != 'G' || data[1] != 'D' || data[2] != 'R') return Err("Not a GDR2 file");
            auto res = GDRMacro::importData(std::span<uint8_t>(data));
            if (res.isErr()) return Err(res.unwrapErr());
            auto const& r = res.unwrap();
            if (r.getVersion() != 2) return Err("Only GDR2 is supported");
            m.tps = r.framerate;
            m.platformer = r.platformer;
            m.levelID = r.levelInfo.id;
            m.levelName = r.levelInfo.name;
            for (auto const& i : r.inputs) m.inputs.push_back({ i.frame, i.button, i.player2, i.down });
        }
        else if (lowerExt(path) == ".json") {
            GEODE_UNWRAP_INTO(m, decodeJson(data));
        }
        else {
            GEODE_UNWRAP_INTO(m, decode(data));
        }
        if (!(m.tps >= 240.0 && m.tps <= MAX_TPS))
            return Err(MAX_TPS > 240.0 ? "Macro TPS must be between 240 and 1000" : "Only 240 TPS macros work on macOS");

        stopBot();
        State::get().macro = std::move(m);
        return Ok();
    }

    // ---------------------------------------------------------------- control

    Result<> startBot(Mode mode) {
        auto& s = State::get();
        if (mode == Mode::Play && s.macro.inputs.empty()) return Err("Load or record a macro first");
        if (auto other = Loader::get()->getLoadedMod("syzzi.click_between_frames")) {
            if (!other->getSettingValue<bool>("soft-toggle"))
                return Err("Turn on Soft Toggle in the Click Between Frames mod first");
        }
        s.mode = Mode::Idle;
        s.clearCbf();
        if (mode == Mode::Record) {
            s.macro = Macro{};
            s.macro.tps = s.tpsOn ? s.tps : 240.0;
            s.macro.cbf = s.cbf;
        }
        s.mode = mode;
        s.index = 0;
        if (auto pl = PlayLayer::get()) {
            if (auto pause = CCDirector::get()->getRunningScene()->getChildByType<PauseLayer>(0)) {
                pause->onResume(nullptr);
            }
            pl->fullReset();
        }
        return Ok();
    }

    void stopBot() {
        auto& s = State::get();
        bool wasPlaying = s.mode == Mode::Play;
        s.mode = Mode::Idle;
        s.clearCbf();
        if (auto pl = PlayLayer::get(); pl && wasPlaying) {
            s.resetting = true; // no click sounds for these releases
            for (int button = 1; button <= 3; button++) {
                pl->handleButton(false, button, true);
                pl->handleButton(false, button, false);
            }
            s.resetting = false;
        }
    }

    // ---------------------------------------------------------------- clicks

    struct ClickSound {
        FMOD::Sound* sound = nullptr;
        std::string loaded;
    };
    static ClickSound s_press, s_release;

    static std::string soundPath(bool down) {
        auto custom = Mod::get()->getSavedValue<std::string>(down ? "press-sound" : "release-sound", "");
        if (!custom.empty()) return custom;
        return Mod::get()->getResourcesDir().join(down ? "press.wav" : "release.wav").string();
    }

    std::string clickSoundName(bool down) {
        auto custom = Mod::get()->getSavedValue<std::string>(down ? "press-sound" : "release-sound", "");
        return custom.empty() ? "Default" : "Custom";
    }

    void playClick(bool down) {
        auto system = FMODAudioEngine::sharedEngine()->m_system;
        auto& click = down ? s_press : s_release;
        auto path = soundPath(down);
        if (click.loaded != path) {
            if (click.sound) click.sound->release();
            click.sound = nullptr;
            click.loaded = path;
            if (system->createSound(path.c_str(), FMOD_DEFAULT, nullptr, &click.sound) != FMOD_OK) {
                click.sound = nullptr;
                log::warn("Could not load click sound {}", path);
            }
        }
        if (!click.sound) return;
        FMOD::Channel* channel = nullptr;
        if (system->playSound(click.sound, nullptr, false, &channel) == FMOD_OK && channel) {
            channel->setVolume(static_cast<float>(State::get().volume));
        }
    }

    Result<> setClickSound(asp::fs::Path const& path, bool down) {
        auto ext = lowerExt(path);
        if (ext != ".mp3" && ext != ".wav") return Err("Only .mp3 or .wav files");
        auto dest = Mod::get()->getSaveDir().join(std::string(down ? "press" : "release") + ext);
        GEODE_UNWRAP_INTO(auto data, utils::file::readBinary(path));
        GEODE_UNWRAP(utils::file::writeBinary(dest, data));
        Mod::get()->setSavedValue(down ? "press-sound" : "release-sound", dest.string());
        (down ? s_press : s_release).loaded.clear();
        return Ok();
    }

    void resetClickSounds() {
        Mod::get()->setSavedValue<std::string>("press-sound", "");
        Mod::get()->setSavedValue<std::string>("release-sound", "");
    }
}
