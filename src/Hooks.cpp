#include "Bot.hpp"
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>

using namespace delta;

static bool isPlayLayer(GJBaseGameLayer* layer) {
    return PlayLayer::get() && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == layer;
}

class $modify(cocos2d::CCScheduler) {
    void update(float dt) {
        auto& s = State::get();
        float speed = s.speedOn ? static_cast<float>(s.speed) : 1.f;

        static float lastPitch = 1.f;
        float pitch = Mod::get()->getSettingValue<bool>("speedhack-audio") ? speed : 1.f;
        if (pitch != lastPitch) {
            FMOD::ChannelGroup* master = nullptr;
            auto system = FMODAudioEngine::sharedEngine()->m_system;
            if (system && system->getMasterChannelGroup(&master) == FMOD_OK && master) {
                master->setPitch(pitch);
                lastPitch = pitch;
            }
        }
        CCScheduler::update(dt * speed);
    }
};

class $modify(DeltaBaseLayer, GJBaseGameLayer) {
    struct Fields {
        double accumulator = 0.0;
    };

    void update(float dt) {
        auto& s = State::get();
        if (!isPlayLayer(this)) return GJBaseGameLayer::update(dt);

        double tps = s.effectiveTps();
        if (s.stepper || tps != 240.0 || s.mode == Mode::Play || (s.speedOn && s.speed != 1.0)) {
            s.tainted = true;
        }
        if (!s.stepper && s.mode == Mode::Idle && tps == 240.0) return GJBaseGameLayer::update(dt);

        if (s.mode != Mode::Idle) {
            m_clickBetweenSteps = false;
            m_clickOnSteps = false;
        }

        // feed the game whole ticks only, so playback does not depend on FPS
        double tick = 1.0 / tps;
        auto fields = m_fields.self();
        int count = 0;
        if (s.stepper) {
            fields->accumulator = 0.0;
            if (s.steps > 0) {
                s.steps--;
                count = 1;
            }
        }
        else {
            fields->accumulator += dt;
            count = static_cast<int>(fields->accumulator / tick + 1e-4);
            fields->accumulator -= count * tick;
            int limit = static_cast<int>(tps / 4);
            if (count > limit) {
                count = limit;
                fields->accumulator = 0.0;
            }
        }
        if (count <= 0) return;

        if (tps == 240.0) {
            s.feed = count * tick;
            GJBaseGameLayer::update(static_cast<float>(s.feed));
        }
        else {
            // the game derives its step count from 240, so one call per tick
            for (int i = 0; i < count && isPlayLayer(this); i++) {
                s.feed = tick;
                GJBaseGameLayer::update(static_cast<float>(tick));
            }
        }
        s.feed = 0.0;
    }

    double getModifiedDelta(float dt) {
        auto& s = State::get();
        if (s.feed <= 0.0 || !isPlayLayer(this)) return GJBaseGameLayer::getModifiedDelta(dt);
        if (m_resumeTimer > 0) {
            m_resumeTimer--;
            return 0.0;
        }
        m_extraDelta = 0.0;
        return s.feed * std::min(m_gameState.m_timeWarp, 1.f);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto& s = State::get();
        if (!isPlayLayer(this)) return GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);

        s.tickFrame = m_gameState.m_currentProgress;
        s.inTick = true;
        if (s.mode == Mode::Play) {
            int64_t offset = Mod::get()->getSettingValue<int64_t>("playback-offset");
            auto const& inputs = s.macro.inputs;
            while (s.index < inputs.size() &&
                   static_cast<int64_t>(inputs[s.index].frame) + offset <= static_cast<int64_t>(s.tickFrame)) {
                auto input = inputs[s.index++];
                s.injecting = true;
                this->handleButton(input.down, input.button, !input.player2);
                s.injecting = false;
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        s.inTick = false;
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        auto& s = State::get();
        if (!isPlayLayer(this)) return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        // during playback the macro owns the controls
        if (s.mode == Mode::Play && !s.injecting && !s.resetting) return;

        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        if (s.resetting) return;

        if (s.mode == Mode::Record) {
            uint64_t frame = s.inTick ? s.tickFrame : m_gameState.m_currentProgress;
            s.macro.inputs.push_back({ frame, static_cast<uint8_t>(button), !isPlayer1, down });
        }
        if (s.clicks) playClick(down);
    }
};

class Overlay : public CCNode {
    CCLabelBMFont* m_status = nullptr;
    CCMenu* m_menu = nullptr;

    bool init() override {
        if (!CCNode::init()) return false;
        auto win = CCDirector::get()->getWinSize();

        m_status = CCLabelBMFont::create("", "chatFont.fnt");
        m_status->setAnchorPoint({ 0.f, 1.f });
        m_status->setPosition({ 6.f, win.height - 6.f });
        m_status->setScale(.7f);
        this->addChild(m_status);

        m_menu = CCMenu::create();
        m_menu->setPosition({ 0.f, 0.f });
        auto step = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Step"), [](auto) {
            State::get().steps++;
        });
        step->setPosition({ win.width - 45.f, 45.f });
        m_menu->addChild(step);
        this->addChild(m_menu);

        this->scheduleUpdate();
        this->update(0.f);
        return true;
    }

    void update(float) override {
        auto& s = State::get();
        m_menu->setVisible(s.stepper);
        auto pl = PlayLayer::get();
        if (!pl || (s.mode == Mode::Idle && !s.stepper)) {
            m_status->setString("");
            return;
        }
        char const* name = s.mode == Mode::Record ? "REC" : s.mode == Mode::Play ? "PLAY" : "STEP";
        m_status->setString(fmt::format(
            "{}  frame {}  inputs {}", name, pl->m_gameState.m_currentProgress, s.macro.inputs.size()
        ).c_str());
        m_status->setColor(s.mode == Mode::Record ? ccc3(255, 90, 100) : ccc3(120, 220, 255));
    }

public:
    static Overlay* create() {
        auto ret = new Overlay();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(DeltaPlayLayer, PlayLayer) {
    struct Fields {
        bool drewHitboxes = false;
    };

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        if (m_uiLayer) m_uiLayer->addChild(Overlay::create(), 100);
    }

    void resetLevel() {
        auto& s = State::get();
        s.resetting = true;
        PlayLayer::resetLevel();
        s.resetting = false;
        s.steps = 0;
        static_cast<DeltaBaseLayer*>(static_cast<GJBaseGameLayer*>(this))->m_fields->accumulator = 0.0;

        uint64_t frame = m_gameState.m_currentProgress;
        if (!m_isPracticeMode || frame == 0) s.tainted = false;
        if (s.mode == Mode::Idle) return;

        // which buttons does the macro hold right before this frame?
        auto& inputs = s.macro.inputs;
        auto end = std::lower_bound(inputs.begin(), inputs.end(), frame, [](Input const& i, uint64_t f) {
            return i.frame < f;
        });
        bool held[2][4] = {};
        for (auto it = inputs.begin(); it != end; ++it) held[it->player2][it->button & 3] = it->down;

        if (s.mode == Mode::Record) {
            // practice respawn (or restart): drop everything after this point
            inputs.erase(end, inputs.end());
            for (int p = 0; p < 2; p++)
                for (int b = 1; b <= 3; b++)
                    if (held[p][b]) inputs.push_back({ frame, static_cast<uint8_t>(b), p == 1, false });
            s.macro.platformer = m_isPlatformer;
            if (m_level) {
                s.macro.levelID = m_level->m_levelID.value();
                s.macro.levelName = std::string(m_level->m_levelName);
            }
        }
        else {
            s.index = end - inputs.begin();
        }

        // make the game's button state match the macro (silently)
        bool playing = s.mode == Mode::Play;
        s.resetting = true;
        for (int p = 0; p < 2; p++)
            for (int b = 1; b <= 3; b++)
                this->handleButton(playing && held[p][b], b, p == 0);
        s.resetting = false;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        auto& s = State::get();
        // the anticheat spike has to reach the game
        if (s.noclip && object != m_anticheatSpike) {
            s.tainted = true;
            return;
        }
        bool testMode = m_isTestMode;
        if (s.safeMode && s.tainted && object != m_anticheatSpike) m_isTestMode = true;
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = testMode;
    }

    void levelComplete() {
        auto& s = State::get();
        if (s.mode == Mode::Record && !s.macro.inputs.empty()) {
            auto res = saveMacro(s.macro.levelName + " (auto)", false);
            Notification::create(res ? "Macro auto-saved" : "Auto-save failed")->show();
        }

        bool testMode = m_isTestMode;
        if (s.safeMode && s.tainted) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = testMode;
        s.mode = Mode::Idle;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        auto& s = State::get();
        if (!m_debugDrawNode) return;
        if (s.hitboxes) {
            bool enabled = m_isDebugDrawEnabled;
            m_isDebugDrawEnabled = true;
            this->updateDebugDraw();
            m_debugDrawNode->setVisible(true);
            m_isDebugDrawEnabled = enabled;
            m_fields->drewHitboxes = true;
        }
        else if (m_fields->drewHitboxes) {
            if (!m_isDebugDrawEnabled) {
                m_debugDrawNode->clear();
                m_debugDrawNode->setVisible(false);
            }
            m_fields->drewHitboxes = false;
        }
    }

    void onQuit() {
        auto& s = State::get();
        s.mode = Mode::Idle; // recorded inputs stay in memory so they can be saved
        s.steps = 0;
        s.feed = 0.0;
        s.stepper = false;
        PlayLayer::onQuit();
    }
};

static void addMenuButton(CCNode* layer, char const* menuID) {
    auto menu = layer->getChildByID(menuID);
    if (!menu) return;
    auto button = CCMenuItemExt::createSpriteExtra(
        CircleButtonSprite::create(CCLabelBMFont::create("DB", "bigFont.fnt")),
        [](auto) { showMenu(); }
    );
    button->setID("delta-button"_spr);
    menu->addChild(button);
    menu->updateLayout();
}

class $modify(PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        addMenuButton(this, "right-button-menu");
    }
};

class $modify(MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        addMenuButton(this, "bottom-menu");
        return true;
    }
};

$on_mod(Loaded) {
    State::get().load();
    listenForKeybindSettingPresses("open-menu", [](Keybind const&, bool down, bool repeat, double) {
        if (down && !repeat) showMenu();
    });
    listenForKeybindSettingPresses("step-frame", [](Keybind const&, bool down, bool, double) {
        if (down && State::get().stepper && PlayLayer::get()) State::get().steps++;
    });
}
