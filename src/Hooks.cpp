#include "Bot.hpp"
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>

using namespace delta;

static bool isPlayLayer(GJBaseGameLayer* layer) {
    return PlayLayer::get() && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == layer;
}

// applies a bot input, recording it if we are recording a CBF macro
static void applyInput(GJBaseGameLayer* layer, Input input) {
    auto& s = State::get();
    s.injecting = true;
    layer->handleButton(input.down, input.button, !input.player2);
    s.injecting = false;
    if (s.mode == Mode::Record) {
        input.frame = s.tickFrame;
        s.macro.inputs.push_back(input);
    }
}

static void flushMidTick(GJBaseGameLayer* layer) {
    auto inputs = std::move(State::get().midTick);
    State::get().midTick.clear();
    for (auto const& input : inputs) applyInput(layer, input);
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
        double lastInputTime = 0.0;
    };

    // turns real click timestamps into (tick, position inside tick)
    void scheduleClicks(int count) {
        auto& s = State::get();
        auto fields = m_fields.self();
        double now = utils::getInputTimestamp();
        double span = now - fields->lastInputTime;
        bool timed = !s.stepper && fields->lastInputTime > 0.0 && span > 0.0 && span < 0.25;

        for (auto const& command : m_queuedButtons) {
            double u = timed ? std::clamp((command.m_timestamp - fields->lastInputTime) / span, 0.0, 0.999999) : 0.0;
            double position = u * count;
            int tick = static_cast<int>(position);
            s.scheduled.push_back({
                static_cast<uint64_t>(m_gameState.m_currentProgress) + tick,
                static_cast<uint8_t>(command.m_button), command.m_isPlayer2, command.m_isPush,
                static_cast<uint16_t>((position - tick) * 65536.0)
            });
        }
        m_queuedButtons.clear();
        fields->lastInputTime = now;
    }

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
        if (s.mode == Mode::Record && s.macro.cbf) {
            this->scheduleClicks(count);
            if (s.safeMode) s.tainted = true;
        }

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

        flushMidTick(this); // left over if the player did not update last tick
        s.split1 = s.split2 = s.p2Done = false;
        s.tickFrame = m_gameState.m_currentProgress;
        s.inTick = true;

        // inputs at the very start of the tick apply now, the rest inside the player update
        auto queue = [&](Input input) {
            if (s.macro.cbf && input.sub > 0) s.midTick.push_back(input);
            else applyInput(this, input);
        };
        if (s.mode == Mode::Record && s.macro.cbf) {
            auto it = s.scheduled.begin();
            for (; it != s.scheduled.end() && it->frame <= s.tickFrame; ++it) queue(*it);
            s.scheduled.erase(s.scheduled.begin(), it);
        }
        else if (s.mode == Mode::Play) {
            int64_t offset = Mod::get()->getSettingValue<int64_t>("playback-offset");
            auto const& inputs = s.macro.inputs;
            while (s.index < inputs.size() &&
                   static_cast<int64_t>(inputs[s.index].frame) + offset <= static_cast<int64_t>(s.tickFrame)) {
                queue(inputs[s.index++]);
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

        if (s.mode == Mode::Record && !s.injecting) {
            uint64_t frame = s.inTick ? s.tickFrame : m_gameState.m_currentProgress;
            s.macro.inputs.push_back({ frame, static_cast<uint8_t>(button), !isPlayer1, down });
        }
        if (s.clicks) playClick(down);
    }
};

// Step splitting adapted from Click Between Frames by theyareonit (MIT, see THIRD_PARTY.md)
static void settle(PlayerObject* p, float stepDelta, float part, bool first, bool startedOnGround) {
    auto layer = PlayLayer::get();
    if (first && ((p->m_yVelocity < 0) ^ p->m_isUpsideDown)) p->m_isOnGround = startedOnGround;
    layer->checkCollisions(p, (!p->m_isOnSlope || p->m_isDart) ? 0.f : stepDelta, true);
    p->updateRotation(part);
    p->m_collisionLogTop->removeAllObjects();
    p->m_collisionLogBottom->removeAllObjects();
    p->m_collisionLogLeft->removeAllObjects();
    p->m_collisionLogRight->removeAllObjects();
    p->m_lastCollisionLeft = p->m_lastCollisionRight = -1;
    p->m_lastCollisionBottom = p->m_lastCollisionTop = -1;
}

// mid-air cube (no orb) etc. just buffers, so splitting it is not needed
static bool shouldSplit(PlayerObject* p, bool click, bool release, bool orb) {
    return p->m_isOnGround || p->m_isDashing || p->m_isDart || p->m_isBird || p->m_isShip ||
        p->m_isSwing || (p->m_isRobot && release) || (orb && click);
}

class $modify(PlayerObject) {
    void update(float dt) {
        auto& s = State::get();
        auto layer = PlayLayer::get();
        if (!layer || s.midStep) return PlayerObject::update(dt);
        if (this == layer->m_player2 && s.p2Done) return; // already advanced with player 1
        if (this != layer->m_player1 || s.midTick.empty()) return PlayerObject::update(dt);

        auto inputs = std::move(s.midTick);
        s.midTick.clear();

        PlayerObject* p1 = this;
        PlayerObject* p2 = layer->m_player2;
        bool dual = layer->m_gameState.m_isDualMode && p2;
        bool click = false, release = false;
        for (auto const& input : inputs) (input.down ? click : release) = true;
        bool orb = p1->m_touchingRings->count() || (dual && p2->m_touchingRings->count());

        s.split1 = shouldSplit(p1, click, release, orb);
        s.split2 = dual && shouldSplit(p2, click, release, orb);
        bool ground1 = p1->m_isOnGround;
        bool ground2 = dual && p2->m_isOnGround;
        s.pos1 = p1->getPosition();
        if (dual) s.pos2 = p2->getPosition();

        s.midStep = true;
        float done = 0.f;
        for (size_t i = 0; i <= inputs.size(); i++) {
            bool last = i == inputs.size();
            float target = last ? 1.f : inputs[i].sub / 65536.f;
            float part = dt * std::max(target - done, 0.00001f);
            s.rotationDelta = part;

            if (s.split1) {
                PlayerObject::update(part);
                if (!last) settle(p1, dt, part, i == 0, ground1);
            }
            else if (last) PlayerObject::update(dt);

            if (dual) {
                if (s.split2) {
                    p2->update(part);
                    if (!last) settle(p2, dt, part, i == 0, ground2);
                }
                else if (last) p2->update(dt);
            }

            if (!last) applyInput(layer, inputs[i]);
            done = target;
        }
        s.midStep = false;
        s.p2Done = dual;
    }

    // the game rotates once more after the step: only rotate by the remaining part
    void updateRotation(float dt) {
        auto& s = State::get();
        auto layer = PlayLayer::get();
        if (layer && !s.midStep) {
            bool first = this == layer->m_player1 && s.split1;
            bool second = this == layer->m_player2 && s.split2;
            if (first || second) {
                PlayerObject::updateRotation(s.rotationDelta);
                m_lastPosition = first ? s.pos1 : s.pos2;
                return;
            }
        }
        PlayerObject::updateRotation(dt);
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
        s.clearCbf();
        m_queuedButtons.clear();
        auto base = static_cast<DeltaBaseLayer*>(static_cast<GJBaseGameLayer*>(this));
        base->m_fields->accumulator = 0.0;
        base->m_fields->lastInputTime = 0.0;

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
            auto res = saveMacro(s.macro.levelName + " (auto)", Format::DeltaBot);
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
        s.clearCbf();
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
