#pragma once

#include "TalkKey.hpp"

#include <QAbstractNativeEventFilter>
#include <QKeySequence>
#include <QObject>

#include <array>
#include <memory>

namespace Acheron {
namespace UI {

// System-wide hotkeys that work while another program has focus, for the voice toggles and
// push-to-talk.
//   Windows  RegisterHotKey, delivered as WM_HOTKEY to this thread
//   macOS    Carbon RegisterEventHotKey (needs no Accessibility permission)
//   X11      a key grab on the root window
//   Wayland  the desktop's GlobalShortcuts portal, where the desktop has the final say on keys
// Nothing polls: each platform delivers the key press as an event. A key that can't be
// registered (taken by another program, no portal) just isn't global; the window's own
// shortcut still works.
//
// The toggles take their key away from other programs. Push-to-talk mustn't, a game may use the
// same key, and it also needs the release, so where the platform can it's only listened to:
//   Windows  raw input
//   X11      XInput 2 raw events
// These see mouse buttons too. macOS and Wayland only offer the ways above, for keys, which report
// the release too.
class GlobalHotkeys : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    enum class Action {
        ToggleMute,
        ToggleDeafen,
        PushToTalk,
    };
    static constexpr int ActionCount = 3;

    explicit GlobalHotkeys(QObject *parent = nullptr);
    ~GlobalHotkeys() override;

    // an empty sequence removes the action's hotkey; only the first key of a sequence is used
    void setHotkeys(const QKeySequence &mute, const QKeySequence &deafen, const TalkKey &talk);

    // Wayland: the desktop asks the user about the keys, so they're bound once, not per call
    [[nodiscard]] static bool confirmedByDesktop();
    // the push-to-talk key is only listened to, so it needn't be one nobody types
    [[nodiscard]] static bool talkKeyCanBeAny();

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
#else
    bool nativeEventFilter(const QByteArray &eventType, void *message, long *result) override;
#endif

    // from the platform code
    void trigger(int action);
    void release(int action);

signals:
    void activated(Acheron::UI::GlobalHotkeys::Action action); // a toggle
    void talkKeyHeldChanged(bool held);

private:
    struct Platform;
    std::unique_ptr<Platform> platform;
    std::array<QKeySequence, ActionCount> keys;
    Qt::MouseButton talkButton = Qt::NoButton;
    bool talkKeyHeld = false;
};

} // namespace UI
} // namespace Acheron
