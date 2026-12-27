#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <algorithm>
#include <map>

using namespace geode::prelude;

static void notify(std::string const& text) {
    Notification::create(text, NotificationIcon::Info)->show();
}

static std::map<std::string, int> loadPieces() {
    std::map<std::string, int> out;
    auto text = Mod::get()->getSettingValue<std::string>("pieces");
    for (auto const& entry : utils::string::split(text, ",")) {
        auto parts = utils::string::split(entry, ":");
        if (parts.size() != 2) continue;
        auto id = utils::numFromString<int>(utils::string::trim(parts[1]));
        if (id) out[utils::string::trim(parts[0])] = id.unwrap();
    }
    return out;
}

// Colors: 0 = main, 1 = accent, 2 = glow
static void setColors(LevelEditorLayer* editor, matjson::Value& plan, int first) {
    char const* names[] = {"main", "accent", "glow"};
    for (int i = 0; i < 3; i++) {
        auto& c = plan["colors"][names[i]];
        if (!c.isArray()) continue;
        auto channel = [&](int n) {
            return static_cast<GLubyte>(std::clamp<int>(c[n].asInt().unwrapOr(255), 0, 255));
        };
        ccColor3B color = {channel(0), channel(1), channel(2)};
        if (auto action = editor->m_effectManager->getColorAction(first + i)) {
            action->m_color = color;
            action->m_fromColor = color;
            action->m_toColor = color;
            action->m_blending = (i == 2);
        }
    }
}

static int decorate(EditorUI* ui, matjson::Value& plan) {
    auto editor = ui->m_editorLayer;
    auto pieces = loadPieces();
    int layer = Mod::get()->getSettingValue<int64_t>("editor-layer");
    int first = Mod::get()->getSettingValue<int64_t>("first-color");

    // Copy first, so new objects never get decorated themselves
    std::vector<GameObject*> targets;
    if (auto selected = ui->getSelectedObjects()) {
        for (auto obj : CCArrayExt<GameObject*>(selected)) targets.push_back(obj);
    }
    if (targets.empty() || !plan["rules"].isArray()) return 0;
    setColors(editor, plan, first);

    int placed = 0;
    int ruleCount = 0;
    for (auto& rule : plan["rules"]) {
        if (++ruleCount > 8) break;
        auto piece = pieces.find(rule["piece"].asString().unwrapOr(""));
        if (piece == pieces.end()) continue;

        auto target = rule["target"].asString().unwrapOr("any");
        auto place = rule["place"].asString().unwrapOr("center");
        auto colorName = rule["color"].asString().unwrapOr("main");
        int color = first + (colorName == "accent" ? 1 : colorName == "glow" ? 2 : 0);
        int every = std::clamp<int>(rule["every"].asInt().unwrapOr(1), 1, 20);
        float scale = std::clamp<float>(rule["scale"].asDouble().unwrapOr(1.0), 0.1, 4.0);
        float gap = std::clamp<float>(rule["offset"].asDouble().unwrapOr(0.0), -90.0, 150.0);
        bool front = rule["layer"].asString().unwrapOr("behind") == "front";

        int matches = 0;
        for (auto obj : targets) {
            bool hazard = obj->m_objectType == GameObjectType::Hazard;
            bool solid = obj->m_objectType == GameObjectType::Solid
                || obj->m_objectType == GameObjectType::Slope;
            if (target == "solid" && !solid) continue;
            if (target == "hazard" && !hazard) continue;
            if (matches++ % every != 0) continue;
            if (placed >= 1500) return placed;

            CCPoint pos = obj->getPosition();
            float rotation = 0.f;
            float d = 30.f + gap;
            if (place == "top") pos.y += 15.f + gap;
            else if (place == "bottom") { pos.y -= 15.f + gap; rotation = 180.f; }
            else if (place == "left") { pos.x -= 15.f + gap; rotation = -90.f; }
            else if (place == "right") { pos.x += 15.f + gap; rotation = 90.f; }
            else if (place == "above") pos.y += d;
            else if (place == "below") pos.y -= d;

            auto deco = editor->createObject(piece->second, pos, false);
            if (!deco) continue;
            deco->setRotation(rotation);
            deco->updateCustomScaleX(scale);
            deco->updateCustomScaleY(scale);
            deco->m_editorLayer = layer;
            deco->m_zLayer = front ? ZLayer::T1 : ZLayer::B2;
            deco->m_isNoTouch = true;
            if (deco->m_baseColor) deco->m_baseColor->m_colorID = color;
            if (deco->m_detailColor) deco->m_detailColor->m_colorID = color;
            placed++;
        }
    }
    return placed;
}

class DecoPopup : public geode::Popup {
    EditorUI* m_ui = nullptr;
    TextInput* m_input = nullptr;
    async::TaskHolder<web::WebResponse> m_request;
    bool m_busy = false;

    bool init(EditorUI* ui) {
        if (!Popup::init(340.f, 160.f)) return false;
        m_ui = ui;
        this->setTitle("AI Auto Deco");

        m_input = TextInput::create(290.f, "e.g. neon purple cave", "bigFont.fnt");
        m_input->setCommonFilter(CommonFilter::Any);
        m_input->setMaxCharCount(150);
        m_mainLayer->addChildAtPosition(m_input, Anchor::Center, {0.f, 8.f});

        auto button = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Decorate"), this, menu_selector(DecoPopup::onGenerate));
        m_buttonMenu->addChildAtPosition(button, Anchor::Bottom, {0.f, 28.f});
        return true;
    }

    void onGenerate(CCObject*) {
        if (m_busy) return;
        auto key = utils::string::trim(Mod::get()->getSettingValue<std::string>("api-key"));
        auto model = utils::string::trim(Mod::get()->getSettingValue<std::string>("model"));
        auto style = std::string(m_input->getString());
        if (key.empty() || model.empty()) return notify("Set API key and model in mod settings");
        if (style.empty()) return notify("Type a style first");

        std::string names;
        for (auto const& [name, id] : loadPieces()) names += name + " ";

        std::string system =
            "You design Geometry Dash decoration. Reply with ONLY JSON: "
            "{\"colors\":{\"main\":[r,g,b],\"accent\":[r,g,b],\"glow\":[r,g,b]},"
            "\"rules\":[{\"piece\":name,\"target\":\"solid|hazard|any\","
            "\"place\":\"top|bottom|left|right|center|above|below\",\"offset\":0,"
            "\"every\":1,\"scale\":1,\"color\":\"main|accent|glow\",\"layer\":\"behind|front\"}]}. "
            "Use 3 to 6 rules. offset is in units (30 = one block). Keep gameplay readable. "
            "Available pieces: " + names;

        auto messages = matjson::Value::array();
        messages.push(matjson::makeObject({{"role", "system"}, {"content", system}}));
        messages.push(matjson::makeObject({{"role", "user"}, {"content", style}}));

        auto request = web::WebRequest();
        request.header("Authorization", "Bearer " + key);
        request.header("Content-Type", "application/json");
        request.bodyJSON(matjson::makeObject({{"model", model}, {"messages", messages}}));

        m_busy = true;
        notify("Designing...");
        m_request.spawn(
            request.post(utils::string::trim(Mod::get()->getSettingValue<std::string>("api-url"))),
            [this](web::WebResponse response) { this->onReply(std::move(response)); });
    }

    void onReply(web::WebResponse response) {
        m_busy = false;
        if (!response.ok()) {
            auto details = fmt::format("Code {}: {}", response.code(),
                response.string().unwrapOr("No details"));
            FLAlertLayer::create("AI Error", details.substr(0, 400), "OK")->show();
            return;
        }

        auto body = response.json().unwrapOr(matjson::Value());
        auto text = body["choices"][0]["message"]["content"].asString().unwrapOr("");
        auto start = text.find('{');
        auto end = text.rfind('}');
        if (start == std::string::npos || end == std::string::npos || end < start) {
            return notify("AI sent no design, try again");
        }
        auto parsed = matjson::parse(text.substr(start, end - start + 1));
        if (!parsed) return notify("AI sent bad JSON, try again");

        auto plan = parsed.unwrap();
        int count = decorate(m_ui, plan);
        notify(fmt::format("Placed {} objects", count));
        if (count > 0) this->onClose(nullptr);
    }

public:
    static DecoPopup* create(EditorUI* ui) {
        auto popup = new DecoPopup();
        if (popup->init(ui)) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }
};

class $modify(DecoEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        auto sprite = ButtonSprite::create("AI Deco");
        sprite->setScale(0.55f);
        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(DecoEditorUI::onDeco));

        auto menu = CCMenu::create();
        menu->setID("ai-deco-menu"_spr);
        menu->setPosition({90.f, CCDirector::get()->getWinSize().height - 65.f});
        menu->addChild(button);
        this->addChild(menu, 100);
        return true;
    }

    void onDeco(CCObject*) {
        auto selected = this->getSelectedObjects();
        if (!selected || selected->count() == 0) return notify("Select some objects first");
        DecoPopup::create(this)->show();
    }
};
