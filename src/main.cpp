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
        for (auto obj : CCArrayExt<GameObject*>(selected)) targets
