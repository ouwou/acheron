#include "GlobalHotkeys.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QTimer>

#include <optional>
#include <utility>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <Carbon/Carbon.h>
#else
#if defined(ACHERON_HOTKEYS_XCB) && QT_VERSION >= QT_VERSION_CHECK(6, 2, 0) && defined(QT_FEATURE_xcb) && QT_FEATURE_xcb == 1
#define ACHERON_HOTKEYS_X11
#include <xcb/xcb.h>
#include <cstdlib>
#ifdef ACHERON_HOTKEYS_XINPUT
#include <QSocketNotifier>
#include <xcb/xinput.h>
#endif
#endif
#ifdef ACHERON_HOTKEYS_PORTAL
#include "GlobalHotkeysPortal.hpp"
#endif
#endif

namespace Acheron {
namespace UI {

namespace {

struct KeyParts
{
    int key = 0;
    Qt::KeyboardModifiers modifiers;
};

std::optional<KeyParts> splitAnyKey(const QKeySequence &sequence)
{
    if (sequence.isEmpty())
        return std::nullopt;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QKeyCombination combination = sequence[0];
    KeyParts parts{ int(combination.key()), combination.keyboardModifiers() };
#else
    const int combined = sequence[0];
    KeyParts parts{ combined & ~int(Qt::KeyboardModifierMask), Qt::KeyboardModifiers(combined & int(Qt::KeyboardModifierMask)) };
#endif
    return parts;
}

// a key that may be taken away from other programs
std::optional<KeyParts> splitKey(const QKeySequence &sequence)
{
    const auto split = splitAnyKey(sequence);
    if (!split)
        return std::nullopt;
    const KeyParts &parts = *split;
    // a bare letter or digit grabbed system-wide would stop it from being typed anywhere
    const bool functionKey = parts.key >= Qt::Key_F1 && parts.key <= Qt::Key_F35;
    const bool hasModifier = parts.modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if (!functionKey && !hasModifier && parts.key != Qt::Key_Pause && parts.key != Qt::Key_ScrollLock)
        return std::nullopt;
    return parts;
}

} // namespace

#if defined(Q_OS_WIN)

namespace {

UINT virtualKey(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return 'A' + (key - Qt::Key_A);
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return '0' + (key - Qt::Key_0);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return VK_F1 + (key - Qt::Key_F1);
    switch (key) {
    case Qt::Key_Space: return VK_SPACE;
    case Qt::Key_Insert: return VK_INSERT;
    case Qt::Key_Delete: return VK_DELETE;
    case Qt::Key_Home: return VK_HOME;
    case Qt::Key_End: return VK_END;
    case Qt::Key_PageUp: return VK_PRIOR;
    case Qt::Key_PageDown: return VK_NEXT;
    case Qt::Key_Left: return VK_LEFT;
    case Qt::Key_Up: return VK_UP;
    case Qt::Key_Right: return VK_RIGHT;
    case Qt::Key_Down: return VK_DOWN;
    case Qt::Key_Pause: return VK_PAUSE;
    case Qt::Key_Print: return VK_SNAPSHOT;
    case Qt::Key_ScrollLock: return VK_SCROLL;
    case Qt::Key_CapsLock: return VK_CAPITAL;
    case Qt::Key_Escape: return VK_ESCAPE;
    case Qt::Key_Tab: return VK_TAB;
    case Qt::Key_Backspace: return VK_BACK;
    case Qt::Key_Return:
    case Qt::Key_Enter: return VK_RETURN;
    default: break;
    }
    if (key >= 0x20 && key < 0x7f) { // punctuation, on whatever layout is active
        const SHORT scanned = VkKeyScanW(WCHAR(key));
        if (scanned != -1)
            return LOBYTE(scanned);
    }
    return 0;
}

struct RawButton
{
    int virtualKey;
    USHORT down;
    USHORT up;
};

RawButton rawButton(Qt::MouseButton button)
{
    switch (button) {
    case Qt::MiddleButton: return { VK_MBUTTON, RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP };
    case Qt::BackButton: return { VK_XBUTTON1, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP };
    case Qt::ForwardButton: return { VK_XBUTTON2, RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP };
    default: return {};
    }
}

bool isDown(int virtualKeyCode)
{
    return GetAsyncKeyState(virtualKeyCode) & 0x8000;
}

// listens to one key or mouse button with raw input, which leaves it to the program it was meant for
class RawKeyListener
{
public:
    explicit RawKeyListener(GlobalHotkeys *hotkeys) : hotkeys(hotkeys)
    {
        // the release never arrives if the screen locks or an admin's window takes focus meanwhile,
        // and the mic mustn't stay open
        QObject::connect(&stillHeld, &QTimer::timeout, &stillHeld, [this] {
            if (!isDown(int(key)))
                setHeld(false);
        });
    }

    ~RawKeyListener() { stop(); }

    bool start(const KeyParts &parts)
    {
        stop();
        key = virtualKey(parts.key);
        modifiers = parts.modifiers;
        return key && listen(KeyboardUsage);
    }

    // the mouse is only listened to for a mouse button: there's no asking for less than all of it,
    // movement included
    bool start(Qt::MouseButton mouseButton)
    {
        stop();
        button = rawButton(mouseButton);
        key = UINT(button.virtualKey);
        modifiers = {};
        return key && listen(MouseUsage);
    }

    void stop()
    {
        setHeld(false);
        if (!window)
            return;
        const RAWINPUTDEVICE device{ 0x01, usage, RIDEV_REMOVE, nullptr };
        RegisterRawInputDevices(&device, 1, sizeof(device));
        DestroyWindow(window);
        window = nullptr;
    }

private:
    static constexpr const wchar_t *WindowClass = L"AcheronTalkKey";
    static constexpr int StillHeldCheckMs = 250;
    static constexpr USHORT MouseUsage = 0x02;
    static constexpr USHORT KeyboardUsage = 0x06;

    bool listen(USHORT deviceUsage)
    {
        if (!createWindow())
            return false;
        usage = deviceUsage;
        const RAWINPUTDEVICE device{ 0x01, usage, RIDEV_INPUTSINK, window };
        if (RegisterRawInputDevices(&device, 1, sizeof(device)))
            return true;
        stop();
        return false;
    }

    bool createWindow()
    {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = &RawKeyListener::onMessage;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = WindowClass;
        RegisterClassW(&windowClass); // fails harmlessly from the second time on
        window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, windowClass.hInstance, nullptr);
        if (window)
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        return window;
    }

    static LRESULT CALLBACK onMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto *self = reinterpret_cast<RawKeyListener *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_INPUT && self) {
            RAWINPUT input;
            UINT size = sizeof(input);
            const UINT read = GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER));
            if (read != UINT(-1) && input.header.dwType == RIM_TYPEKEYBOARD)
                self->onKey(input.data.keyboard.VKey, !(input.data.keyboard.Flags & RI_KEY_BREAK));
            else if (read != UINT(-1) && input.header.dwType == RIM_TYPEMOUSE)
                self->onMouse(input.data.mouse.usButtonFlags);
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void onKey(UINT changedKey, bool pressed)
    {
        if (changedKey == key && (!pressed || modifiersDown()))
            setHeld(pressed);
    }

    void onMouse(USHORT flags)
    {
        if (flags & button.down)
            setHeld(true);
        if (flags & button.up)
            setHeld(false);
    }

    bool modifiersDown() const
    {
        return (!(modifiers & Qt::ControlModifier) || isDown(VK_CONTROL)) &&
               (!(modifiers & Qt::ShiftModifier) || isDown(VK_SHIFT)) &&
               (!(modifiers & Qt::AltModifier) || isDown(VK_MENU)) &&
               (!(modifiers & Qt::MetaModifier) || isDown(VK_LWIN) || isDown(VK_RWIN));
    }

    void setHeld(bool nowHeld)
    {
        if (nowHeld == held)
            return;
        held = nowHeld;
        if (held) {
            stillHeld.start(StillHeldCheckMs);
            hotkeys->trigger(int(GlobalHotkeys::Action::PushToTalk));
        } else {
            stillHeld.stop();
            hotkeys->release(int(GlobalHotkeys::Action::PushToTalk));
        }
    }

    GlobalHotkeys *hotkeys;
    HWND window = nullptr;
    USHORT usage = 0;
    UINT key = 0; // for a mouse button, its virtual key
    RawButton button{};
    Qt::KeyboardModifiers modifiers;
    bool held = false;
    QTimer stillHeld;
};

} // namespace

struct GlobalHotkeys::Platform
{
    std::array<bool, ActionCount> registered{};
    RawKeyListener talkKey;

    explicit Platform(GlobalHotkeys *self) : talkKey(self) { }

    bool add(int action, const KeyParts &parts)
    {
        const UINT vk = virtualKey(parts.key);
        if (!vk)
            return false;
        UINT modifiers = MOD_NOREPEAT;
        if (parts.modifiers & Qt::ControlModifier)
            modifiers |= MOD_CONTROL;
        if (parts.modifiers & Qt::ShiftModifier)
            modifiers |= MOD_SHIFT;
        if (parts.modifiers & Qt::AltModifier)
            modifiers |= MOD_ALT;
        if (parts.modifiers & Qt::MetaModifier)
            modifiers |= MOD_WIN;
        // no window: WM_HOTKEY goes to this (the GUI) thread's queue
        registered[action] = RegisterHotKey(nullptr, action + 1, modifiers, vk);
        return registered[action];
    }

    void remove(int action)
    {
        if (registered[action])
            UnregisterHotKey(nullptr, action + 1);
        registered[action] = false;
    }

    bool filter(GlobalHotkeys *self, const QByteArray &eventType, void *message)
    {
        if (eventType != "windows_generic_MSG")
            return false;
        const MSG *msg = static_cast<const MSG *>(message);
        if (msg->message != WM_HOTKEY || msg->hwnd)
            return false;
        const int action = int(msg->wParam) - 1;
        if (action < 0 || action >= ActionCount || !registered[action])
            return false;
        self->trigger(action);
        return true;
    }

    void setAll(GlobalHotkeys *, const std::array<QKeySequence, ActionCount> &keys, Qt::MouseButton talkButton)
    {
        for (int action : { int(Action::ToggleMute), int(Action::ToggleDeafen) }) {
            remove(action);
            if (auto parts = splitKey(keys[action]))
                add(action, *parts);
        }
        if (talkButton != Qt::NoButton)
            talkKey.start(talkButton);
        else if (auto parts = splitAnyKey(keys[int(Action::PushToTalk)]))
            talkKey.start(*parts);
        else
            talkKey.stop();
    }
};

#elif defined(Q_OS_MACOS)

namespace {

constexpr OSType HotkeySignature = 0x41434852; // 'ACHR'

int macKeyCode(int key)
{
    static const int letters[] = {
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I,
        kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z,
    };
    static const int digits[] = {
        kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9,
    };
    static const int functions[] = {
        kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6, kVK_F7, kVK_F8, kVK_F9, kVK_F10,
        kVK_F11, kVK_F12, kVK_F13, kVK_F14, kVK_F15, kVK_F16, kVK_F17, kVK_F18, kVK_F19, kVK_F20,
    };
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return letters[key - Qt::Key_A];
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return digits[key - Qt::Key_0];
    if (key >= Qt::Key_F1 && key <= Qt::Key_F20)
        return functions[key - Qt::Key_F1];
    switch (key) {
    case Qt::Key_Space: return kVK_Space;
    case Qt::Key_Delete: return kVK_ForwardDelete;
    case Qt::Key_Home: return kVK_Home;
    case Qt::Key_End: return kVK_End;
    case Qt::Key_PageUp: return kVK_PageUp;
    case Qt::Key_PageDown: return kVK_PageDown;
    case Qt::Key_Left: return kVK_LeftArrow;
    case Qt::Key_Up: return kVK_UpArrow;
    case Qt::Key_Right: return kVK_RightArrow;
    case Qt::Key_Down: return kVK_DownArrow;
    case Qt::Key_Escape: return kVK_Escape;
    case Qt::Key_Tab: return kVK_Tab;
    case Qt::Key_Backspace: return kVK_Delete;
    case Qt::Key_Return:
    case Qt::Key_Enter: return kVK_Return;
    default: return -1;
    }
}

OSStatus onHotkey(EventHandlerCallRef, EventRef event, void *data)
{
    EventHotKeyID id;
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) == noErr &&
        id.signature == HotkeySignature) {
        auto *hotkeys = static_cast<GlobalHotkeys *>(data);
        if (GetEventKind(event) == kEventHotKeyReleased)
            hotkeys->release(int(id.id) - 1);
        else
            hotkeys->trigger(int(id.id) - 1);
    }
    return noErr;
}

} // namespace

struct GlobalHotkeys::Platform
{
    EventHandlerRef handler = nullptr;
    std::array<EventHotKeyRef, ActionCount> refs{};

    explicit Platform(GlobalHotkeys *) { }

    ~Platform()
    {
        for (int action = 0; action < ActionCount; ++action)
            remove(action);
        if (handler)
            RemoveEventHandler(handler);
    }

    bool add(GlobalHotkeys *self, int action, const KeyParts &parts)
    {
        const int code = macKeyCode(parts.key);
        if (code < 0)
            return false;
        if (!handler) {
            const EventTypeSpec events[] = { { kEventClassKeyboard, kEventHotKeyPressed }, { kEventClassKeyboard, kEventHotKeyReleased } };
            InstallEventHandler(GetApplicationEventTarget(), &onHotkey, 2, events, self, &handler);
        }
        // Qt's Control is the Command key on macOS, and its Meta is Control
        UInt32 modifiers = 0;
        if (parts.modifiers & Qt::ControlModifier)
            modifiers |= cmdKey;
        if (parts.modifiers & Qt::MetaModifier)
            modifiers |= controlKey;
        if (parts.modifiers & Qt::AltModifier)
            modifiers |= optionKey;
        if (parts.modifiers & Qt::ShiftModifier)
            modifiers |= shiftKey;
        const EventHotKeyID id{ HotkeySignature, UInt32(action + 1) };
        return RegisterEventHotKey(UInt32(code), modifiers, id, GetApplicationEventTarget(), 0, &refs[action]) == noErr;
    }

    void remove(int action)
    {
        if (refs[action])
            UnregisterEventHotKey(refs[action]);
        refs[action] = nullptr;
    }

    bool filter(GlobalHotkeys *, const QByteArray &, void *) { return false; }

    void setAll(GlobalHotkeys *self, const std::array<QKeySequence, ActionCount> &keys, Qt::MouseButton)
    {
        for (int action = 0; action < ActionCount; ++action) {
            remove(action);
            if (auto parts = splitKey(keys[action]))
                add(self, action, *parts);
        }
    }
};

#else // X11 and Wayland

namespace {

// the X keysym for a Qt key (Latin-1 keysyms equal their character)
quint32 keysymFor(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return 'a' + (key - Qt::Key_A);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
        return 0xffbe + (key - Qt::Key_F1);
    switch (key) {
    case Qt::Key_Space: return 0x0020;
    case Qt::Key_Insert: return 0xff63;
    case Qt::Key_Delete: return 0xffff;
    case Qt::Key_Home: return 0xff50;
    case Qt::Key_End: return 0xff57;
    case Qt::Key_PageUp: return 0xff55;
    case Qt::Key_PageDown: return 0xff56;
    case Qt::Key_Left: return 0xff51;
    case Qt::Key_Up: return 0xff52;
    case Qt::Key_Right: return 0xff53;
    case Qt::Key_Down: return 0xff54;
    case Qt::Key_Pause: return 0xff13;
    case Qt::Key_Print: return 0xff61;
    case Qt::Key_ScrollLock: return 0xff14;
    case Qt::Key_CapsLock: return 0xffe5;
    case Qt::Key_Escape: return 0xff1b;
    case Qt::Key_Tab: return 0xff09;
    case Qt::Key_Backspace: return 0xff08;
    case Qt::Key_Return:
    case Qt::Key_Enter: return 0xff0d;
    default: break;
    }
    if (key > 0x20 && key < 0x7f)
        return quint32(key);
    return 0;
}

#ifdef ACHERON_HOTKEYS_X11
xcb_keycode_t keycodeFor(xcb_connection_t *connection, quint32 keysym)
{
    const xcb_setup_t *setup = xcb_get_setup(connection);
    const int count = setup->max_keycode - setup->min_keycode + 1;
    xcb_get_keyboard_mapping_reply_t *reply = xcb_get_keyboard_mapping_reply(
            connection, xcb_get_keyboard_mapping(connection, setup->min_keycode, uint8_t(count)), nullptr);
    if (!reply)
        return 0;
    xcb_keycode_t found = 0;
    const xcb_keysym_t *keysyms = xcb_get_keyboard_mapping_keysyms(reply);
    const int length = xcb_get_keyboard_mapping_keysyms_length(reply);
    const int perKeycode = qMax(1, int(reply->keysyms_per_keycode));
    for (int i = 0; i < length; ++i) {
        if (keysyms[i] == keysym) {
            found = xcb_keycode_t(setup->min_keycode + i / perKeycode);
            break;
        }
    }
    std::free(reply);
    return found;
}

uint16_t x11Modifiers(Qt::KeyboardModifiers modifiers)
{
    uint16_t mask = 0;
    if (modifiers & Qt::ShiftModifier)
        mask |= XCB_MOD_MASK_SHIFT;
    if (modifiers & Qt::ControlModifier)
        mask |= XCB_MOD_MASK_CONTROL;
    if (modifiers & Qt::AltModifier)
        mask |= XCB_MOD_MASK_1;
    if (modifiers & Qt::MetaModifier)
        mask |= XCB_MOD_MASK_4;
    return mask;
}

#ifdef ACHERON_HOTKEYS_XINPUT
uint32_t x11Button(Qt::MouseButton button)
{
    switch (button) {
    case Qt::MiddleButton: return 2;
    case Qt::BackButton: return 8; // 4 to 7 are the wheel
    case Qt::ForwardButton: return 9;
    default: return 0;
    }
}

// listens to one key or mouse button with XInput 2 raw events, which leave it to the program it was meant for (a
// grab would even hold back every other key until it's let go). On a connection of its own, to
// stay out of the way of what Qt asks XInput for.
class RawKeyListener
{
public:
    explicit RawKeyListener(GlobalHotkeys *hotkeys) : hotkeys(hotkeys) { }
    ~RawKeyListener() { stop(); }

    bool start(const KeyParts &parts)
    {
        if (!connect())
            return false;
        const quint32 keysym = keysymFor(parts.key);
        key = keysym ? keycodeFor(connection, keysym) : 0;
        modifiers = x11Modifiers(parts.modifiers);
        return listen(XCB_INPUT_RAW_KEY_PRESS, XCB_INPUT_XI_EVENT_MASK_RAW_KEY_PRESS | XCB_INPUT_XI_EVENT_MASK_RAW_KEY_RELEASE);
    }

    bool start(Qt::MouseButton button)
    {
        if (!connect())
            return false;
        key = x11Button(button);
        modifiers = 0;
        return listen(XCB_INPUT_RAW_BUTTON_PRESS, XCB_INPUT_XI_EVENT_MASK_RAW_BUTTON_PRESS | XCB_INPUT_XI_EVENT_MASK_RAW_BUTTON_RELEASE);
    }

    void stop()
    {
        setHeld(false);
        notifier.reset();
        if (connection)
            xcb_disconnect(connection);
        connection = nullptr;
    }

private:
    bool connect()
    {
        stop();
        connection = xcb_connect(nullptr, nullptr);
        const xcb_query_extension_reply_t *extension =
                xcb_connection_has_error(connection) ? nullptr : xcb_get_extension_data(connection, &xcb_input_id);
        if (!extension || !extension->present || !supportsRawEvents()) {
            stop();
            return false;
        }
        opcode = extension->major_opcode;
        return true;
    }

    bool listen(uint16_t pressEvent, uint32_t events)
    {
        if (!key) {
            stop();
            return false;
        }
        pressType = pressEvent;
        root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;

        struct
        {
            xcb_input_event_mask_t header{ XCB_INPUT_DEVICE_ALL_MASTER, 1 };
            uint32_t mask = 0;
        } select;
        select.mask = events;
        xcb_input_xi_select_events(connection, root, 1, &select.header);
        xcb_flush(connection);

        notifier = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(connection), QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, notifier.get(), [this] { readEvents(); });
        return true;
    }

    bool supportsRawEvents() const
    {
        xcb_input_xi_query_version_reply_t *version =
                xcb_input_xi_query_version_reply(connection, xcb_input_xi_query_version(connection, 2, 2), nullptr);
        const bool supported = version && version->major_version >= 2;
        std::free(version);
        return supported;
    }

    void readEvents()
    {
        while (xcb_generic_event_t *event = xcb_poll_for_event(connection)) {
            const auto *generic = reinterpret_cast<xcb_ge_generic_event_t *>(event);
            if ((event->response_type & ~0x80) == XCB_GE_GENERIC && generic->extension == opcode) {
                // laid out the same for a button
                const auto *raw = reinterpret_cast<xcb_input_raw_key_press_event_t *>(event);
                const bool pressed = generic->event_type == pressType;
                if (raw->detail == key && (held || !pressed || modifiersDown()))
                    setHeld(pressed);
            }
            std::free(event);
        }
        if (xcb_connection_has_error(connection)) {
            notifier->setEnabled(false);
            setHeld(false);
        }
    }

    bool modifiersDown() const
    {
        if (!modifiers)
            return true;
        xcb_query_pointer_reply_t *pointer = xcb_query_pointer_reply(connection, xcb_query_pointer(connection, root), nullptr);
        const bool down = pointer && (pointer->mask & modifiers) == modifiers;
        std::free(pointer);
        return down;
    }

    void setHeld(bool nowHeld)
    {
        if (nowHeld == held)
            return;
        held = nowHeld;
        if (held)
            hotkeys->trigger(int(GlobalHotkeys::Action::PushToTalk));
        else
            hotkeys->release(int(GlobalHotkeys::Action::PushToTalk));
    }

    GlobalHotkeys *hotkeys;
    xcb_connection_t *connection = nullptr;
    xcb_window_t root = 0;
    uint8_t opcode = 0;
    uint32_t key = 0; // the keycode, or the button's number
    uint16_t pressType = 0;
    uint16_t modifiers = 0;
    bool held = false;
    std::unique_ptr<QSocketNotifier> notifier;
};
#endif

#endif

#ifdef ACHERON_HOTKEYS_PORTAL
// in the order of GlobalHotkeys::Action
const QStringList &portalActions()
{
    static const QStringList ids{ QStringLiteral("toggle-mute"), QStringLiteral("toggle-deafen"), QStringLiteral("push-to-talk") };
    return ids;
}

// the shortcut spec's trigger text the portal takes, e.g. CTRL+SHIFT+m
QString portalTrigger(const QKeySequence &sequence)
{
    auto parts = splitKey(sequence);
    if (!parts)
        return {};
    QString name;
    if (parts->key >= Qt::Key_A && parts->key <= Qt::Key_Z)
        name = QChar('a' + (parts->key - Qt::Key_A));
    else if (parts->key >= Qt::Key_0 && parts->key <= Qt::Key_9)
        name = QChar('0' + (parts->key - Qt::Key_0));
    else if (parts->key >= Qt::Key_F1 && parts->key <= Qt::Key_F35)
        name = QStringLiteral("F%1").arg(parts->key - Qt::Key_F1 + 1);
    else
        return {}; // let the desktop ask
    QStringList pieces;
    if (parts->modifiers & Qt::ControlModifier)
        pieces << QStringLiteral("CTRL");
    if (parts->modifiers & Qt::AltModifier)
        pieces << QStringLiteral("ALT");
    if (parts->modifiers & Qt::ShiftModifier)
        pieces << QStringLiteral("SHIFT");
    if (parts->modifiers & Qt::MetaModifier)
        pieces << QStringLiteral("LOGO");
    pieces << name;
    return pieces.join(QLatin1Char('+'));
}
#endif

} // namespace

struct GlobalHotkeys::Platform
{
#ifdef ACHERON_HOTKEYS_X11
    static constexpr uint16_t ModifierMask = XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | XCB_MOD_MASK_4;
    // grabs are exact, so each is repeated with Caps Lock and Num Lock on
    static constexpr uint16_t LockVariants[] = { 0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2 };

    struct Grab
    {
        xcb_keycode_t keycode = 0;
        uint16_t modifiers = 0;
    };
    xcb_connection_t *connection = nullptr;
    xcb_window_t root = 0;
    std::array<Grab, ActionCount> grabs{};
#ifdef ACHERON_HOTKEYS_XINPUT
    std::unique_ptr<RawKeyListener> talkKey;
#endif
#endif
#ifdef ACHERON_HOTKEYS_PORTAL
    GlobalHotkeysPortal *portal = nullptr;
#endif

    explicit Platform(GlobalHotkeys *self)
    {
        const QString platformName = QGuiApplication::platformName();
#ifdef ACHERON_HOTKEYS_X11
        if (platformName == QLatin1String("xcb")) {
            if (auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
                connection = x11->connection();
                if (connection)
                    root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;
#ifdef ACHERON_HOTKEYS_XINPUT
                talkKey = std::make_unique<RawKeyListener>(self);
#endif
            }
        }
#endif
#ifdef ACHERON_HOTKEYS_PORTAL
        if (platformName.startsWith(QLatin1String("wayland")) && GlobalHotkeysPortal::available()) {
            portal = new GlobalHotkeysPortal(self);
            QObject::connect(portal, &GlobalHotkeysPortal::activated, self, [self](const QString &id) { self->trigger(portalActions().indexOf(id)); });
            QObject::connect(portal, &GlobalHotkeysPortal::deactivated, self, [self](const QString &id) { self->release(portalActions().indexOf(id)); });
        }
#endif
        Q_UNUSED(self);
        Q_UNUSED(platformName);
    }

    ~Platform()
    {
#ifdef ACHERON_HOTKEYS_X11
        for (int action = 0; action < ActionCount; ++action)
            ungrab(action);
#endif
    }

#ifdef ACHERON_HOTKEYS_X11
    bool grab(int action, const KeyParts &parts)
    {
        const quint32 keysym = keysymFor(parts.key);
        const xcb_keycode_t keycode = keysym ? keycodeFor(connection, keysym) : 0;
        if (!keycode)
            return false;
        const uint16_t modifiers = x11Modifiers(parts.modifiers);

        bool ok = true;
        for (uint16_t variant : LockVariants) {
            xcb_void_cookie_t cookie = xcb_grab_key_checked(connection, 1, root, modifiers | variant, keycode,
                                                            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
            if (xcb_generic_error_t *error = xcb_request_check(connection, cookie)) {
                std::free(error);
                ok = false; // another program holds it
            }
        }
        grabs[action] = { keycode, modifiers };
        if (!ok)
            ungrab(action);
        return ok;
    }

    void ungrab(int action)
    {
        if (!connection || !grabs[action].keycode)
            return;
        for (uint16_t variant : LockVariants)
            xcb_ungrab_key(connection, grabs[action].keycode, root, grabs[action].modifiers | variant);
        xcb_flush(connection);
        grabs[action] = {};
    }
#endif

    bool filter(GlobalHotkeys *self, const QByteArray &eventType, void *message)
    {
#ifdef ACHERON_HOTKEYS_X11
        if (!connection || eventType != "xcb_generic_event_t")
            return false;
        const auto *event = static_cast<const xcb_generic_event_t *>(message);
        if ((event->response_type & ~0x80) != XCB_KEY_PRESS)
            return false;
        const auto *press = reinterpret_cast<const xcb_key_press_event_t *>(event);
        for (int action = 0; action < ActionCount; ++action) {
            if (grabs[action].keycode && press->detail == grabs[action].keycode &&
                (press->state & ModifierMask) == grabs[action].modifiers) {
                self->trigger(action);
                return true;
            }
        }
#else
        Q_UNUSED(self);
        Q_UNUSED(eventType);
        Q_UNUSED(message);
#endif
        return false;
    }

    void setAll(GlobalHotkeys *, const std::array<QKeySequence, ActionCount> &keys, Qt::MouseButton talkButton)
    {
#ifdef ACHERON_HOTKEYS_X11
        if (connection) {
            for (int action : { int(Action::ToggleMute), int(Action::ToggleDeafen) }) {
                ungrab(action);
                if (auto parts = splitKey(keys[action]))
                    grab(action, *parts);
            }
            xcb_flush(connection);
#ifdef ACHERON_HOTKEYS_XINPUT
            if (talkButton != Qt::NoButton)
                talkKey->start(talkButton);
            else if (auto parts = splitAnyKey(keys[int(Action::PushToTalk)]))
                talkKey->start(*parts);
            else
                talkKey->stop();
#endif
        }
#endif
#ifdef ACHERON_HOTKEYS_PORTAL
        if (portal) {
            QList<GlobalHotkeysPortal::Shortcut> shortcuts;
            if (splitKey(keys[int(Action::ToggleMute)]))
                shortcuts.append({ QStringLiteral("toggle-mute"), GlobalHotkeys::tr("Toggle mute"), portalTrigger(keys[int(Action::ToggleMute)]) });
            if (splitKey(keys[int(Action::ToggleDeafen)]))
                shortcuts.append({ QStringLiteral("toggle-deafen"), GlobalHotkeys::tr("Toggle deafen"), portalTrigger(keys[int(Action::ToggleDeafen)]) });
            if (!keys[int(Action::PushToTalk)].isEmpty())
                shortcuts.append({ QStringLiteral("push-to-talk"), GlobalHotkeys::tr("Push to talk"), portalTrigger(keys[int(Action::PushToTalk)]) });
            portal->bind(shortcuts);
        }
#endif
        Q_UNUSED(keys);
        Q_UNUSED(talkButton);
    }
};

#endif

GlobalHotkeys::GlobalHotkeys(QObject *parent) : QObject(parent), platform(std::make_unique<Platform>(this))
{
    QCoreApplication::instance()->installNativeEventFilter(this);
}

GlobalHotkeys::~GlobalHotkeys()
{
    QCoreApplication::instance()->removeNativeEventFilter(this);
    platform->setAll(this, {}, Qt::NoButton);
}

bool GlobalHotkeys::confirmedByDesktop()
{
    return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

bool GlobalHotkeys::talkKeyCanBeAny()
{
#if defined(Q_OS_WIN)
    return true;
#elif defined(ACHERON_HOTKEYS_X11) && defined(ACHERON_HOTKEYS_XINPUT)
    return QGuiApplication::platformName() == QLatin1String("xcb");
#else
    return false;
#endif
}

void GlobalHotkeys::setHotkeys(const QKeySequence &mute, const QKeySequence &deafen, const TalkKey &talk)
{
    const std::array<QKeySequence, ActionCount> wanted{ mute, deafen, talk.key };
    if (wanted == keys && talk.button == talkButton)
        return;
    keys = wanted;
    talkButton = talk.button;
    release(int(Action::PushToTalk)); // a key that's no longer watched is never seen let go
    platform->setAll(this, keys, talkButton);
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
bool GlobalHotkeys::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *)
#else
bool GlobalHotkeys::nativeEventFilter(const QByteArray &eventType, void *message, long *)
#endif
{
    return platform->filter(this, eventType, message);
}

void GlobalHotkeys::trigger(int action)
{
    if (action == int(Action::PushToTalk)) {
        if (!std::exchange(talkKeyHeld, true))
            emit talkKeyHeldChanged(true);
    } else if (action >= 0 && action < ActionCount) {
        emit activated(Action(action));
    }
}

void GlobalHotkeys::release(int action)
{
    if (action == int(Action::PushToTalk) && std::exchange(talkKeyHeld, false))
        emit talkKeyHeldChanged(false);
}

} // namespace UI
} // namespace Acheron
