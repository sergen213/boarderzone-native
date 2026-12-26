#include "keyboard_bindings.hpp"
#include <QCoreApplication>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <Qt>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using Keys = boarder::KeyboardBindings;

void check(bool condition, const char* why) {
    if (!condition) throw std::logic_error(why);
}

void expect_defaults(const Keys& keys) {
    constexpr SDL_Keycode defaults[]{SDLK_LCTRL, SDLK_LSHIFT, SDLK_LALT, SDLK_LEFT,
                                     SDLK_RIGHT, SDLK_UP, SDLK_DOWN, SDLK_LCTRL};
    for (int i = 0; i < Keys::count; ++i)
        check(keys[i].code == defaults[i], "Invalid or missing table did not restore all eight original keys");
}

void expect_saved() {
    const Keys keys;
    check(keys[Keys::jump].code == SDLK_SPACE && keys[Keys::cant].code == SDLK_SPACE,
          "Saving a duplicate binding displaced another action");
    check(keys[Keys::forward].code == SDLK_KP_8, "Keypad direction became a number-row key");
    check(keys[Keys::menu].code == SDLK_RETURN && keys[Keys::menu].alternate == SDLK_KP_ENTER,
          "Menu row did not retain the Enter binding");
}

void preferences() {
    Keys keys;
    expect_defaults(keys);
    check(keys.assign(Keys::jump, Qt::Key_Space, false) && keys.assign(Keys::cant, Qt::Key_Space, false) &&
          keys.assign(Keys::forward, Qt::Key_8, true) && keys.assign(Keys::menu, Qt::Key_Enter, true),
          "Cannot edit keyboard bindings");
    check(!keys.assign(Keys::jump, Qt::Key_Escape, false), "Bound the cancel key");
    check(!std::getenv("BZ_KEYBOARD"), "Saved keyboard bindings leaked into the environment");
    check(QProcess::execute(QCoreApplication::applicationFilePath(), {"--read"}) == 0,
          "New process could not read the menu's saved bindings");

    check(!setenv("BZ_KEYBOARD", "Q,W,E,A,D,8,2,TAB", 1), "Cannot set keyboard override");
    Keys session;
    check(session[Keys::jump].code == SDLK_Q && session[Keys::forward].code == SDLK_8,
          "Saved controls took precedence over the session override");
    check(session.assign(Keys::menu, Qt::Key_Backtab, false) && session.assign(Keys::left, Qt::Key_Q, false),
          "Cannot edit session bindings");
    const Keys edited;
    check(edited[Keys::jump].code == SDLK_Q && edited[Keys::left].code == SDLK_Q &&
          edited[Keys::menu].code == SDLK_TAB, "Session edits did not reach the next reader");
    check(!setenv("BZ_KEYBOARD", "A,B,C,D,E,F,G,INVALID", 1), "Cannot set malformed keyboard override");
    Keys malformed;
    expect_defaults(malformed);
    check(malformed.assign(Keys::jump, Qt::Key_J, false), "Cannot repair malformed session table");
    unsetenv("BZ_KEYBOARD");
    expect_saved();
}

void malformed_preferences() {
    QSettings settings("boarderzone-native", "viewer");
    for (const auto* table : {"A,B,C,D,E,F,G", "A,B,C,D,E,F,G,H,I", "A,B,C,,E,F,G,H", "A,B,C,D,E,F,G,INVALID"}) {
        settings.setValue("controls/keyboard", QString::fromLatin1(table));
        settings.sync();
        check(settings.status() == QSettings::NoError, "Cannot write malformed keyboard fixture");
        expect_defaults(Keys{});
    }
    check(Keys{}.assign(Keys::menu, Qt::Key_M, false), "Cannot repair invalid saved bindings");
    const Keys repaired;
    check(repaired[Keys::jump].code == SDLK_LCTRL && repaired[Keys::menu].code == SDLK_M,
          "Repair carried over a partial saved table");
}
} // namespace

int main(int argc, char** argv) try {
    QCoreApplication application(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--read") {
        expect_saved();
        return 0;
    }
    QTemporaryDir config;
    check(config.isValid(), "Cannot create keyboard fixture");
    const auto root = config.path().toStdString();
    if (setenv("XDG_CONFIG_HOME", root.c_str(), 1) || setenv("XDG_CONFIG_DIRS", root.c_str(), 1) ||
        unsetenv("BZ_KEYBOARD")) throw std::runtime_error("Cannot isolate keyboard preferences");
    preferences();
    malformed_preferences();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
