/** Reuse the isolated-world value gate from Rust's WebIDL event implementation. */
#include "serialization/EventValues.h"
#include <LibJS/HostClassBuilder.h>
#include <LibWeb/DOM/Event.h>

extern "C" {
void firefly_event_value_changed(Web::DOM::Event* event, JS::Realm* writer);
bool firefly_event_value_read(JS::Realm* realm, Web::DOM::Event* event, JSValue* value);
}

void firefly_event_value_changed(Web::DOM::Event* event, JS::Realm* writer)
{
    Firefly::EventValues::changed(*event, writer);
}

bool firefly_event_value_read(JS::Realm* realm, Web::DOM::Event* event, JSValue* value)
{
    auto result = Firefly::EventValues::read(*realm, *event, JS::HostABI::value_from_abi(*value));
    if (result.is_error()) {
        *value = JS::HostABI::value_to_abi(result.error_value());
        return false;
    }

    *value = JS::HostABI::value_to_abi(result.value());
    return true;
}
