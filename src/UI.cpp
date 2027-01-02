#include "Bot.hpp"
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>

using namespace delta;

namespace {

constexpr ccColor4F WHITE_CARD { 1.f, 1.f, 1.f, .09f };
constexpr ccColor4F WHITE_EDGE { 1.f, 1.f, 1.f, .22f };
constexpr ccColor4F ACCENT { .25f, .62f, 1.f, .85f };
constexpr ccColor4F DANGER { 1.f, .30f, .40f, .80f };
constexpr ccColor4F GREEN { .24f, .82f, .50f, .90f };

void paintRound(CCDrawNode* node, CCSize size, float radius, ccColor4F fill, ccColor4F edge = WHITE_EDGE) {
    constexpr int STEPS = 8;
    CCPoint points[(STEPS + 1) * 4];
    CCPoint centers[4] = {
        { size.width - radius, size.height - radius }, { radius, size.height - radius },
        { radius, radius }, { size.width - radius, radius }
    };
    int n = 0;
    for (int corner = 0; corner < 4; corner++) {
        for (int i = 0; i <= STEPS; i++) {
            float a = (corner + i / float(STEPS)) * 1.5707963f;
            points[n++] = centers[corner] + CCPoint { std::cos(a) * radius, std::sin(a) * radius };
        }
    }
    node->clear();
    node->drawPolygon(points, n, fill, .4f, edge);
}

CCDrawNode* roundRect(CCSize size, float radius, ccColor4F fill, ccColor4F edge = WHITE_EDGE) {
    auto node = CCDrawNode::create();
    node->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
    node->setContentSize(size);
    node->setAnchorPoint({ .5f, .5f });
    paintRound(node, size, radius, fill, edge);
    return node;
}

// Blurs and refracts whatever is behind the panel
class GlassNode : public CCNode {
    CCRenderTexture* m_capture = nullptr;
    CCGLProgram* m_program = nullptr;
    CCNode* m_owner = nullptr;
    int m_tick = 0;

    bool init(CCSize size, CCNode* owner) {
        if (!CCNode::init()) return false;
        m_owner = owner;
        this->setContentSize(size);

        static char const* vertex = R"(
            attribute vec4 a_position;
            attribute vec2 a_texCoord;
            varying vec2 v_pos;
            void main() {
                gl_Position = CC_MVPMatrix * a_position;
                v_pos = a_texCoord;
            }
        )";
        static char const* fragment = R"(
            varying vec2 v_pos;
            uniform vec2 u_size;
            uniform vec2 u_origin;
            uniform vec2 u_scale;
            uniform vec2 u_win;
            uniform vec2 u_max;

            float shape(vec2 p) {
                float r = 22.0;
                vec2 half_ = u_size * 0.5;
                vec2 q = abs(p - half_) - half_ + r;
                return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
            }
            vec3 back(vec2 p) {
                vec2 uv = clamp((u_origin + p * u_scale) / u_win, 0.0, 1.0);
                return texture2D(CC_Texture0, uv * u_max).rgb;
            }
            void main() {
                float d = shape(v_pos);
                if (d > 0.5) discard;
                vec2 normal = normalize(vec2(
                    shape(v_pos + vec2(1.0, 0.0)) - shape(v_pos - vec2(1.0, 0.0)),
                    shape(v_pos + vec2(0.0, 1.0)) - shape(v_pos - vec2(0.0, 1.0))
                ) + vec2(0.00001));
                float edge = clamp(1.0 + d / 20.0, 0.0, 1.0);
                vec2 p = v_pos - normal * edge * edge * 24.0;
                float blur = mix(10.0, 2.0, edge);
                vec3 color = vec3(0.0);
                for (int i = 0; i < 32; i++) {
                    float a = float(i) * 2.39996;
                    float r = sqrt((float(i) + 0.5) / 32.0) * blur;
                    color += back(p + vec2(cos(a), sin(a)) * r);
                }
                color /= 32.0;
                vec2 split = -normal * edge * edge * 5.0;
                color.r += (back(p + split).r - back(p).r) * 0.6;
                color.b += (back(p - split).b - back(p).b) * 0.6;
                color = color * 0.48 + vec3(0.07, 0.09, 0.15);
                color += 0.07 * smoothstep(0.35, 1.0, v_pos.y / u_size.y);
                float light = abs(dot(normal, normalize(vec2(-0.6, 0.8))));
                color += smoothstep(-2.0, 0.0, d) * (0.18 + 0.7 * light * light);
                color += edge * edge * 0.08;
                gl_FragColor = vec4(color, clamp(0.5 - d, 0.0, 1.0));
            }
        )";

        auto program = new CCGLProgram();
        if (program->initWithVertexShaderByteArray(vertex, fragment)) {
            program->addAttribute(kCCAttributeNamePosition, kCCVertexAttrib_Position);
            program->addAttribute(kCCAttributeNameTexCoord, kCCVertexAttrib_TexCoords);
            if (program->link()) {
                program->updateUniforms();
                m_program = program;
            }
        }
        if (!m_program) {
            program->release();
            // fallback: a plain tinted panel
            auto flat = roundRect(size, 22.f, { .09f, .11f, .18f, .93f });
            flat->setPosition(size / 2);
            this->addChild(flat);
        }
        else {
            auto win = CCDirector::get()->getWinSize();
            m_capture = CCRenderTexture::create(static_cast<int>(win.width), static_cast<int>(win.height));
            if (m_capture) m_capture->retain();
            this->scheduleUpdate();
        }
        return true;
    }

    void update(float) override {
        auto scene = CCDirector::get()->getRunningScene();
        if (!m_capture || !scene || (m_tick++ % 2)) return;
        bool visible = m_owner->isVisible();
        m_owner->setVisible(false);
        m_capture->beginWithClear(0.f, 0.f, 0.f, 1.f);
        scene->visit();
        m_capture->end();
        m_owner->setVisible(visible);
    }

    void draw() override {
        if (!m_program || !m_capture) return;
        auto texture = m_capture->getSprite()->getTexture();
        auto size = this->getContentSize();
        auto win = CCDirector::get()->getWinSize();
        auto origin = this->convertToWorldSpace({ 0.f, 0.f });
        auto corner = this->convertToWorldSpace({ size.width, size.height });
        auto pixels = texture->getContentSizeInPixels();

        m_program->use();
        m_program->setUniformsForBuiltins();
        auto set = [&](char const* name, float x, float y) {
            m_program->setUniformLocationWith2f(m_program->getUniformLocationForName(name), x, y);
        };
        set("u_size", size.width, size.height);
        set("u_origin", origin.x, origin.y);
        set("u_scale", (corner.x - origin.x) / size.width, (corner.y - origin.y) / size.height);
        set("u_win", win.width, win.height);
        set("u_max", pixels.width / texture->getPixelsWide(), pixels.height / texture->getPixelsHigh());

        GLfloat quad[] = { 0, 0, size.width, 0, 0, size.height, size.width, size.height };
        ccGLBindTexture2D(texture->getName());
        ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ccGLEnableVertexAttribs(kCCVertexAttribFlag_Position | kCCVertexAttribFlag_TexCoords);
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

public:
    ~GlassNode() {
        CC_SAFE_RELEASE(m_capture);
        CC_SAFE_RELEASE(m_program);
    }
    static GlassNode* create(CCSize size, CCNode* owner) {
        auto ret = new GlassNode();
        if (ret->init(size, owner)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

constexpr float W = 430.f, H = 270.f;
constexpr float LEFT = 118.f, RIGHT = W - 14.f, MID = (LEFT + RIGHT) / 2.f;

class DeltaMenu : public Popup {
    CCNode* m_page = nullptr;
    CCDrawNode* m_highlight = nullptr;
    CCLabelBMFont* m_status = nullptr;
    std::vector<Ref<CCNode>> m_controls;
    TextInput* m_name = nullptr;
    TaskHolder<file::PickResult> m_picker;
    int m_tab = 0;
    int m_listPage = 0;

    bool init() {
        if (!Popup::init(W, H)) return false;
        this->setID("delta-menu"_spr);
        m_bgSprite->setVisible(false);
        m_closeBtn->setVisible(false);
        m_closeBtn->setEnabled(false);

        m_mainLayer->addChild(GlassNode::create({ W, H }, this), -5);

        auto side = roundRect({ 96.f, H - 20.f }, 16.f, WHITE_CARD);
        side->setPosition({ 58.f, H / 2 });
        m_mainLayer->addChild(side, -4);

        m_highlight = roundRect({ 84.f, 30.f }, 14.f, ACCENT);
        m_highlight->setPosition({ 58.f, tabY(0) });
        m_mainLayer->addChild(m_highlight, -3);

        m_page = CCNode::create();
        m_mainLayer->addChild(m_page, -2);

        auto title = CCLabelBMFont::create("Delta Bot", "goldFont.fnt");
        title->setScale(.55f);
        title->setPosition({ 58.f, H - 30.f });
        m_mainLayer->addChild(title);

        char const* names[] = { "Bot", "Macros", "Assist", "Clicks" };
        for (int i = 0; i < 4; i++) {
            auto hit = CCNode::create();
            hit->setContentSize({ 84.f, 30.f });
            auto label = CCLabelBMFont::create(names[i], "chatFont.fnt");
            label->setPosition({ 42.f, 16.f });
            label->setScale(.85f);
            hit->addChild(label);
            auto item = CCMenuItemExt::createSpriteExtra(hit, [this, i](auto) { this->selectTab(i); });
            item->setPosition({ 58.f, tabY(i) });
            m_buttonMenu->addChild(item);
        }

        auto close = roundRect({ 22.f, 22.f }, 11.f, DANGER);
        auto x = CCLabelBMFont::create("x", "chatFont.fnt");
        x->setPosition({ 11.f, 12.f });
        close->addChild(x);
        auto closeItem = CCMenuItemExt::createSpriteExtra(close, [this](auto) { this->onClose(nullptr); });
        closeItem->setPosition({ W - 18.f, H - 18.f });
        m_buttonMenu->addChild(closeItem);

        this->build();
        this->scheduleUpdate();
        return true;
    }

    static float tabY(int i) { return H - 68.f - i * 38.f; }

    void onClose(CCObject* sender) override {
        State::get().save();
        Popup::onClose(sender);
    }

    void update(float) override {
        if (!m_status) return;
        auto& s = State::get();
        char const* mode = s.mode == Mode::Record ? "Recording" : s.mode == Mode::Play ? "Playing" : "Idle";
        m_status->setString(fmt::format(
            "{}{}  |  {} inputs  |  {:.0f} TPS", mode,
            (s.mode == Mode::Idle && s.macro.inputs.empty() ? s.cbf : s.macro.cbf) ? " (CBF)" : "", s.macro.inputs.size(),
            s.macro.inputs.empty() && s.mode == Mode::Idle ? (s.tpsOn ? s.tps : 240.0) : s.macro.tps
        ).c_str());
    }

    void selectTab(int tab) {
        if (tab == m_tab) return;
        m_tab = tab;
        m_highlight->stopAllActions();
        m_highlight->setScaleY(1.35f);
        m_highlight->setScaleX(.9f);
        m_highlight->runAction(CCEaseBackOut::create(CCMoveTo::create(.28f, { 58.f, tabY(tab) })));
        m_highlight->runAction(CCEaseElasticOut::create(CCScaleTo::create(.5f, 1.f), .4f));
        this->refresh();
    }

    // rebuild next frame, so a button is never deleted inside its own callback
    void refresh() {
        queueInMainThread([self = Ref(this)] { self->build(); });
    }

    void report(Result<> const& result, char const* success) {
        auto text = result ? std::string(success) : result.unwrapErr();
        Notification::create(text, result ? NotificationIcon::Success : NotificationIcon::Error)->show();
    }

    // ------------------------------------------------------------ widgets

    void card(float y, float height) {
        auto node = roundRect({ RIGHT - LEFT, height }, 11.f, WHITE_CARD);
        node->setPosition({ MID, y });
        m_page->addChild(node);
    }

    CCLabelBMFont* text(std::string const& value, CCPoint pos, float scale = .75f, bool left = true, float maxWidth = 200.f) {
        auto label = CCLabelBMFont::create(value.c_str(), "chatFont.fnt");
        label->setAnchorPoint({ left ? 0.f : .5f, .5f });
        label->setPosition(pos);
        label->limitLabelWidth(maxWidth, scale, .1f);
        m_page->addChild(label);
        return label;
    }

    template <class F>
    void button(char const* title, CCPoint pos, float width, ccColor4F color, F callback) {
        auto node = roundRect({ width, 26.f }, 13.f, color);
        auto label = CCLabelBMFont::create(title, "chatFont.fnt");
        label->setPosition({ width / 2, 14.f });
        label->limitLabelWidth(width - 8.f, .75f, .1f);
        node->addChild(label);
        auto item = CCMenuItemExt::createSpriteExtra(node, [callback](auto) mutable { callback(); });
        item->setPosition(pos);
        m_buttonMenu->addChild(item);
        m_controls.push_back(item);
    }

    void toggle(float y, char const* title, bool& value) {
        card(y, 30.f);
        text(title, { LEFT + 12.f, y });
        CCSize size { 40.f, 20.f };
        ccColor4F off { 1.f, 1.f, 1.f, .16f };
        auto track = roundRect(size, 10.f, value ? GREEN : off);
        auto knob = roundRect({ 16.f, 16.f }, 8.f, { 1.f, 1.f, 1.f, .97f });
        knob->setPosition({ value ? 30.f : 10.f, 10.f });
        track->addChild(knob);
        auto item = CCMenuItemExt::createSpriteExtra(track, [&value, track, knob, size, off](auto) {
            value = !value;
            paintRound(track, size, 10.f, value ? GREEN : off);
            knob->stopAllActions();
            knob->runAction(CCEaseBackOut::create(CCMoveTo::create(.18f, { value ? 30.f : 10.f, 10.f })));
            State::get().save();
        });
        item->setPosition({ RIGHT - 28.f, y });
        m_buttonMenu->addChild(item);
        m_controls.push_back(item);
    }

    void checkbox(float y, char const* title, bool& value) {
        card(y, 30.f);
        text(title, { LEFT + 12.f, y }, .7f, true, RIGHT - LEFT - 50.f);
        CCSize size { 20.f, 20.f };
        ccColor4F off { 1.f, 1.f, 1.f, .10f };
        auto box = roundRect(size, 5.f, value ? ACCENT : off);
        auto tick = CCDrawNode::create();
        tick->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
        tick->drawSegment({ 5.f, 10.f }, { 8.5f, 6.5f }, 1.3f, { 1.f, 1.f, 1.f, 1.f });
        tick->drawSegment({ 8.5f, 6.5f }, { 15.f, 13.5f }, 1.3f, { 1.f, 1.f, 1.f, 1.f });
        tick->setVisible(value);
        box->addChild(tick);
        auto item = CCMenuItemExt::createSpriteExtra(box, [&value, box, tick, size, off](auto) {
            value = !value;
            paintRound(box, size, 5.f, value ? ACCENT : off);
            tick->setVisible(value);
            State::get().save();
        });
        item->setPosition({ RIGHT - 20.f, y });
        m_buttonMenu->addChild(item);
        m_controls.push_back(item);
    }

    TextInput* input(CCPoint pos, float width, std::string const& value, char const* hint) {
        auto box = TextInput::create(width, hint, "chatFont.fnt");
        box->setString(value);
        box->setScale(.75f);
        box->setPosition(pos);
        m_mainLayer->addChild(box, 110);
        m_controls.push_back(box);
        return box;
    }

    void number(float y, double& value, double min, double max) {
        auto box = input({ RIGHT - 90.f, y }, 70.f, fmt::format("{:g}", value), "value");
        box->setCommonFilter(CommonFilter::Float);
        box->setCallback([&value, min, max](std::string const& str) {
            if (auto parsed = numFromString<double>(str)) value = std::clamp(parsed.unwrap(), min, max);
        });
    }

    // ------------------------------------------------------------ pages

    void build() {
        for (auto& node : m_controls) node->removeFromParent();
        m_controls.clear();
        m_page->removeAllChildren();
        m_status = nullptr;
        m_name = nullptr;

        char const* headings[] = { "Record and replay", "Saved macros", "Assist tools", "Click bot" };
        text(headings[m_tab], { LEFT + 4.f, H - 20.f }, .9f);

        if (m_tab == 0) this->botPage();
        else if (m_tab == 1) this->macroPage();
        else if (m_tab == 2) this->assistPage();
        else this->clickPage();
    }

    void control(Mode mode) {
        auto result = startBot(mode);
        if (!result) return this->report(result, "");
        if (PlayLayer::get()) this->onClose(nullptr);
        else Notification::create("Armed: now enter a level", NotificationIcon::Info)->show();
    }

    void botPage() {
        auto& s = State::get();
        card(210.f, 36.f);
        m_status = text("", { MID, 210.f }, .75f, false, RIGHT - LEFT - 16.f);
        this->update(0.f);

        button("Record", { LEFT + 48.f, 168.f }, 90.f, DANGER, [this] { control(Mode::Record); });
        button("Play", { MID, 168.f }, 90.f, GREEN, [this] { control(Mode::Play); });
        button("Stop", { RIGHT - 48.f, 168.f }, 90.f, WHITE_EDGE, [this] { stopBot(); });

        card(96.f, 82.f);
        text("Name, then save as", { LEFT + 12.f, 122.f });
        auto suggested = s.macro.levelName.empty() ? std::string("my macro") : s.macro.levelName;
        m_name = input({ MID, 101.f }, 320.f, suggested, "name");
        button(".deltabot", { MID - 102.f, 72.f }, 96.f, ACCENT, [this] { save(Format::DeltaBot); });
        button("GDR2", { MID, 72.f }, 96.f, ACCENT, [this] { save(Format::GDR2); });
        button("JSON", { MID + 102.f, 72.f }, 96.f, ACCENT, [this] { save(Format::Json); });
        checkbox(32.f, "CBF botting for new recordings (.deltabot only)", s.cbf);
    }

    void save(Format format) {
        report(saveMacro(std::string(m_name->getString()), format), "Macro saved");
    }

    void load(asp::fs::Path const& path) {
        report(loadMacro(path), "Macro loaded");
    }

    void macroPage() {
        auto files = listMacros();
        int pages = std::max(1, (static_cast<int>(files.size()) + 3) / 4);
        m_listPage = (m_listPage + pages) % pages;

        for (int row = 0; row < 4; row++) {
            int i = m_listPage * 4 + row;
            if (i >= static_cast<int>(files.size())) break;
            auto path = files[i];
            float y = 214.f - row * 36.f;
            card(y, 32.f);
            text(path.filename() ? path.filename()->string() : std::string("?"), { LEFT + 10.f, y }, .7f, true, 170.f);
            button("Load", { RIGHT - 70.f, y }, 52.f, ACCENT, [this, path] { load(path); });
            button("Del", { RIGHT - 22.f, y }, 34.f, DANGER, [self = Ref(this), path] {
                createQuickPopup("Delete macro", "Delete this file permanently?", "Cancel", "Delete",
                    [self, path](auto, bool yes) {
                        if (!yes) return;
                        (void)asp::fs::removeFile(path);
                        self->refresh();
                    });
            });
        }
        if (files.empty()) text("No macros yet. Record one or import a file.", { MID, 170.f }, .7f, false, 280.f);

        text(fmt::format("Page {}/{}", m_listPage + 1, pages), { MID, 68.f }, .65f, false);
        button("<", { LEFT + 20.f, 68.f }, 34.f, WHITE_EDGE, [this] { m_listPage--; refresh(); });
        button(">", { RIGHT - 20.f, 68.f }, 34.f, WHITE_EDGE, [this] { m_listPage++; refresh(); });

        button("Import file", { MID - 72.f, 30.f }, 130.f, ACCENT, [this] {
            m_picker.spawn(
                file::pick(file::PickMode::OpenFile, { std::nullopt, { { "Macros", { "*.deltabot", "*.gdr2", "*.json" } } } }),
                [this](file::PickResult result) {
                    if (!result) return;
                    auto picked = std::move(result).unwrap();
                    if (!picked) return;
                    auto loaded = loadMacro(*picked);
                    if (loaded) {
                        // keep a copy in the macro folder
                        if (auto name = picked->filename()) {
                            auto dest = macroDir().join(*name);
                            if (!dest.exists()) (void)asp::fs::copy(*picked, dest);
                        }
                    }
                    report(loaded, "Macro imported");
                    refresh();
                });
        });
        button("Open folder", { MID + 72.f, 30.f }, 130.f, WHITE_EDGE, [] { file::openFolder(macroDir()); });
    }

    void assistPage() {
        auto& s = State::get();
        toggle(214.f, "Speedhack", s.speedOn);
        number(214.f, s.speed, .05, 10.0);
        if (MAX_TPS > 240.0) {
            toggle(180.f, "TPS bypass (240-1000)", s.tpsOn);
            number(180.f, s.tps, 240.0, MAX_TPS);
        }
        else {
            card(180.f, 30.f);
            text("TPS bypass: not available on macOS", { LEFT + 12.f, 180.f });
        }
        toggle(146.f, "Frame stepper", s.stepper);
        toggle(112.f, "Noclip", s.noclip);
        toggle(78.f, "Show hitboxes", s.hitboxes);
        toggle(44.f, "Safe mode (no progress when cheating)", s.safeMode);
    }

    void pickSound(bool down) {
        m_picker.spawn(
            file::pick(file::PickMode::OpenFile, { std::nullopt, { { "Audio", { "*.mp3", "*.wav" } } } }),
            [this, down](file::PickResult result) {
                if (!result) return;
                auto picked = std::move(result).unwrap();
                if (!picked) return;
                report(setClickSound(*picked, down), "Sound changed");
                refresh();
            });
    }

    void clickPage() {
        auto& s = State::get();
        toggle(214.f, "Click sounds", s.clicks);
        for (bool down : { true, false }) {
            float y = down ? 174.f : 136.f;
            card(y, 32.f);
            text(fmt::format("{}: {}", down ? "Press" : "Release", clickSoundName(down)), { LEFT + 12.f, y }, .75f, true, 130.f);
            button("Choose", { RIGHT - 90.f, y }, 68.f, ACCENT, [this, down] { pickSound(down); });
            button("Test", { RIGHT - 28.f, y }, 44.f, WHITE_EDGE, [down] { playClick(down); });
        }
        card(96.f, 32.f);
        text("Volume (0-2)", { LEFT + 12.f, 96.f });
        number(96.f, s.volume, 0.0, 2.0);
        button("Use default sounds", { MID, 48.f }, 160.f, WHITE_EDGE, [this] {
            resetClickSounds();
            refresh();
        });
    }

public:
    void close() { this->onClose(nullptr); }

    static DeltaMenu* create() {
        auto ret = new DeltaMenu();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

}

void delta::showMenu() {
    auto scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    if (auto open = scene->getChildByID("delta-menu"_spr)) {
        static_cast<DeltaMenu*>(open)->close();
        return;
    }
    if (auto play = PlayLayer::get(); play && !scene->getChildByType<PauseLayer>(0)) {
        play->pauseGame(false);
    }
    DeltaMenu::create()->show();
}
