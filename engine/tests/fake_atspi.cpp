// Minimal stand-in for libatspi.so.0, loaded by the AT-SPI provider through
// LLAVON_IME_ATSPI_LIBRARY. It mirrors how the real library delivers events:
// listener callbacks run from an idle source attached to the context given to
// atspi_set_main_context(), or to g_main_context_default() when none was set,
// exactly like libatspi's deferred message queue.

#include <atspi/atspi.h>
#include <glib-object.h>

#include <mutex>
#include <string>

namespace {

std::mutex g_mutex;
bool g_initialized = false;
GMainContext* g_main_context = nullptr;
AtspiEventListenerSimpleCB g_callback = nullptr;
std::string g_text;
GObject* g_source = nullptr;

GObject* new_object() { return static_cast<GObject*>(g_object_new(G_TYPE_OBJECT, nullptr)); }

gboolean deliver_event(gpointer) {
    AtspiEventListenerSimpleCB callback = nullptr;
    GObject* source = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        callback = g_callback;
        if (g_source == nullptr) g_source = new_object();
        source = static_cast<GObject*>(g_object_ref(g_source));
    }
    if (callback != nullptr) {
        AtspiEvent event{};
        event.type = const_cast<gchar*>("object:text-caret-moved");
        event.source = reinterpret_cast<AtspiAccessible*>(source);
        callback(&event);
    }
    g_object_unref(source);
    return G_SOURCE_REMOVE;
}

}  // namespace

extern "C" {

__attribute__((visibility("default"))) int atspi_init(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_initialized = true;
    g_main_context = nullptr;
    return 0;
}

__attribute__((visibility("default"))) gboolean atspi_is_initialized(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_initialized;
}

__attribute__((visibility("default"))) void atspi_set_timeout(gint, gint) {}

__attribute__((visibility("default"))) void atspi_set_main_context(GMainContext* context) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_main_context = context;
}

__attribute__((visibility("default"))) int atspi_exit(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_initialized = false;
    g_callback = nullptr;
    return 0;
}

__attribute__((visibility("default"))) gint atspi_get_desktop_count(void) { return 0; }

__attribute__((visibility("default"))) AtspiAccessible* atspi_get_desktop(gint) { return nullptr; }

__attribute__((visibility("default"))) AtspiText* atspi_accessible_get_text_iface(AtspiAccessible*) {
    return reinterpret_cast<AtspiText*>(new_object());
}

__attribute__((visibility("default"))) AtspiRole atspi_accessible_get_role(AtspiAccessible*, GError**) {
    return ATSPI_ROLE_ENTRY;
}

__attribute__((visibility("default"))) gint atspi_accessible_get_child_count(AtspiAccessible*, GError**) {
    return 0;
}

__attribute__((visibility("default"))) AtspiAccessible* atspi_accessible_get_child_at_index(AtspiAccessible*, gint,
                                                                                            GError**) {
    return nullptr;
}

__attribute__((visibility("default"))) AtspiStateSet* atspi_accessible_get_state_set(AtspiAccessible*) {
    return reinterpret_cast<AtspiStateSet*>(new_object());
}

__attribute__((visibility("default"))) gboolean atspi_state_set_contains(AtspiStateSet*, AtspiStateType state) {
    return state == ATSPI_STATE_FOCUSED;
}

__attribute__((visibility("default"))) gint atspi_text_get_caret_offset(AtspiText*, GError**) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return static_cast<gint>(g_utf8_strlen(g_text.c_str(), -1));
}

__attribute__((visibility("default"))) gchar* atspi_text_get_text(AtspiText*, gint start, gint end, GError**) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_utf8_substring(g_text.c_str(), start, end);
}

__attribute__((visibility("default"))) AtspiEventListener* atspi_event_listener_new_simple(
    AtspiEventListenerSimpleCB callback, GDestroyNotify) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_callback = callback;
    return reinterpret_cast<AtspiEventListener*>(new_object());
}

__attribute__((visibility("default"))) gboolean atspi_event_listener_register(AtspiEventListener*, const gchar*,
                                                                              GError**) {
    return TRUE;
}

// Test hook: the focused field now holds `text`; queue a caret event the way
// libatspi defers bus messages.
__attribute__((visibility("default"))) void llavon_fake_atspi_emit_text(const char* text) {
    GMainContext* context = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_text = text;
        context = g_main_context;
    }
    GSource* source = g_idle_source_new();
    g_source_set_callback(source, &deliver_event, nullptr, nullptr);
    g_source_attach(source, context);
    g_source_unref(source);
}

// Test hook: whether the bus is currently attached to a non-default context.
__attribute__((visibility("default"))) gboolean llavon_fake_atspi_has_main_context(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_main_context != nullptr;
}

}  // extern "C"
