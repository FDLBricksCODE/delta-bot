#pragma once
#include <Geode/Geode.hpp>
#include <asp/fs.hpp>

using namespace geode::prelude;

namespace delta {
    enum class Mode { Idle, Record, Play };
    enum class Format { DeltaBot, GDR2, Json };

#ifdef GEODE_IS_MACOS
    // the delta function is inlined on macOS, so the physics rate cannot be changed
    constexpr double MAX_TPS = 240.0;
#else
    constexpr double MAX_TPS = 1000.0;
#endif

    struct Input {
        uint64_t frame;
        uint8_t button; // 1 jump, 2 left, 3 right
        bool player2;
        bool down;
        uint16_t sub = 0; // CBF: position inside the tick, in 1/65536ths
    };

    struct Macro {
        uint32_t levelID = 0;
        std::string levelName;
        double tps = 240.0;
        bool platformer = false;
        bool cbf = false; // only .deltabot can hold this
        std::vector<Input> inputs;
    };

    struct State {
        Mode mode = Mode::Idle;
        Macro macro;
        size_t index = 0;        // next input to play
        uint64_t tickFrame = 0;  // frame of the tick being processed
        bool inTick = false;
        bool injecting = false;
        bool resetting = false;
        bool tainted = false;    // a cheat was used this attempt
        double feed = 0.0;       // exact delta handed to the game
        int steps = 0;           // pending frame-stepper steps

        // CBF botting
        std::vector<Input> scheduled; // real clicks waiting for their tick
        std::vector<Input> midTick;   // inputs to apply inside the current tick
        bool midStep = false, split1 = false, split2 = false, p2Done = false;
        float rotationDelta = 0.f;
        cocos2d::CCPoint pos1, pos2;
        void clearCbf() {
            scheduled.clear();
            midTick.clear();
            split1 = split2 = p2Done = false;
        }

        bool speedOn = false, tpsOn = false, stepper = false, noclip = false;
        bool hitboxes = false, clicks = false, safeMode = true, cbf = false;
        double speed = 1.0, tps = 480.0, volume = 1.0;

        static State& get();
        void load();
        void save() const;
        double effectiveTps() const {
            if (mode != Mode::Idle) return macro.tps;
            return tpsOn ? std::min(tps, MAX_TPS) : 240.0;
        }
    };

    asp::fs::Path macroDir();
    std::vector<asp::fs::Path> listMacros();
    Result<> saveMacro(std::string const& name, Format format);
    Result<> loadMacro(asp::fs::Path const& path);

    Result<> startBot(Mode mode);
    void stopBot();

    void playClick(bool down);
    Result<> setClickSound(asp::fs::Path const& path, bool down);
    void resetClickSounds();
    std::string clickSoundName(bool down);

    void showMenu();
}
