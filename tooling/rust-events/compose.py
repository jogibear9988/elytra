"""Keep Firefly's payload policy on the Rust event construction and access paths."""

import hashlib

PINS = {
    "dom/custom_event.rs": "f8140f39229ee948b4a50e3c6a7fbf4f8f34bce1d702cfd6e97ec82d349ca2a3",
    "html/error_event.rs": "9bdc2086c06f96bbc1c7095492c4934a9907cd86d8793c475b11f171c8a9427b",
    "html/message_event.rs": "f0afe8e6802957fb0c6055e52b143c3b537272b2b17d2eccbc8d93b32be6ee4a",
}
DOM_PIN = "9efcbeaec9e919ef619209ac7163a750b7b138001d32488e27a9504dc95bdb24"
TRACE_PIN = "adc0c73c2660a838fa59cd2ba4113fd2903c467cd5b804747a98558f62d4e606"
NATIVE_CREATION = "        object.event.set_owner(object);\n        object\n"
NATIVE_CHANGED = (
    "        object.event.set_owner(object);\n"
    "        crate::firefly_event_values::changed(&object.event, None);\n"
    "        object\n"
)
MESSAGE_PORT_PAYLOAD = """// Native forwarding uses the trusted event cell without running JavaScript getters.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn firefly_message_event_port_payload(owner: *mut c_void, value: &mut u64) -> bool {
    // SAFETY: The native caller checked the interface and borrows a live MessageEvent owner.
    let message = unsafe { crate::bindings::interface::cell_from_abi::<MessageEvent>(owner) };
    let ports = message.state.borrow().ports.clone();
    if !ports.is_empty() {
        for port in ports {
            port.close_steps();
        }
        return false;
    }
    *value = message.data_value().to_raw();
    true
}

"""


def constructor(before, extra=""):
    return (
        f"        Ok(Self::create(cx.vm(), cx.realm(), &r#type, {before}{extra}))\n",
        f"        let object = Self::create(cx.vm(), cx.realm(), &r#type, {before}{extra});\n"
        "        crate::firefly_event_values::changed(&object.event, Some(cx.realm()));\n"
        "        Ok(object)\n",
    )


def getter(name, original, value, declaration=""):
    signature = f"    pub(crate) fn {name}(&self, "
    result = "WebIdlResult<Value> {\n"
    return (
        signature + f"_: &mut CallContext) -> {result}        Ok({original})\n",
        signature
        + f"cx: &mut CallContext) -> {result}"
        + declaration
        + f"        crate::firefly_event_values::read(&self.event, cx, {value})\n",
    )


def write_realm(before):
    return (
        before,
        before
        + "        crate::firefly_event_values::changed(&self.event, cx.vm().current_realm());\n",
    )


RUST_EDITS = {
    "dom/custom_event.rs": (
        (NATIVE_CREATION, NATIVE_CHANGED),
        constructor("event_init_dict"),
        getter(
            "detail",
            "*self.detail.borrow()",
            "detail",
            "        let detail = *self.detail.borrow();\n",
        ),
        write_realm("        *self.detail.borrow_mut(cx.vm()) = detail;\n"),
    ),
    "html/error_event.rs": (
        (NATIVE_CREATION, NATIVE_CHANGED),
        constructor("event_init_dict"),
        getter("error", "self.error", "self.error"),
    ),
    "html/message_event.rs": (
        (NATIVE_CREATION, NATIVE_CHANGED),
        constructor("event_init_dict", ", None"),
        getter("data", "self.data_value()", "self.data_value()"),
        write_realm("        self.ports_arrays.clear();\n"),
        (
            "impl Wrappable for MessageEvent {\n",
            MESSAGE_PORT_PAYLOAD + "impl Wrappable for MessageEvent {\n",
        ),
    ),
}
TRACE_INCLUDE = "#include <LibWeb/Bindings/Event.h>\n"
TRACE_EDITS = (
    (
        TRACE_INCLUDE,
        TRACE_INCLUDE
        + "#include <LibWeb/Bindings/IntrinsicDefinitions.h>\n"
        + '#include "serialization/EventValues.h"\n',
    ),
    (
        "    visitor.visit(m_touch_target_list);\n",
        "    visitor.visit(m_touch_target_list);\n"
        "    if (rust_event_owner(Bindings::InterfaceName::CustomEvent)\n"
        "        || rust_event_owner(Bindings::InterfaceName::ErrorEvent)\n"
        "        || rust_event_owner(Bindings::InterfaceName::MessageEvent))\n"
        "        Firefly::EventValues::visit(*this, visitor);\n",
    ),
)


def compose(source, edits):
    output = source
    for before, after in edits:
        if output.count(before) != 1 or after in output:
            raise ValueError("Review event value storage, getter or trace seam")
        output = output.replace(before, after, 1)
    restored = output
    for before, after in reversed(edits):
        if restored.count(after) != 1:
            raise ValueError("Ambiguous event value seam reversal")
        restored = restored.replace(after, before, 1)
    if restored != source:
        raise ValueError("Event value composition changed unrelated bytes")
    return output


def checked(source, digest, edits):
    if hashlib.sha256(source.encode()).hexdigest() != digest:
        raise ValueError("Review the event value source pin")
    output = compose(source, edits)
    for invalid in (
        output,
        *(source + before for before, _ in edits),
        *(source.replace(before, "") for before, _ in edits),
    ):
        try:
            compose(invalid, edits)
        except ValueError:
            continue
        raise AssertionError("Missing, duplicate or previously composed event seam accepted")
    return output


if __name__ == "__main__":
    import argparse
    from pathlib import Path

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trace-source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = checked(args.trace_source.read_text(), TRACE_PIN, TRACE_EDITS)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != output:
        args.output.write_text(output)
    print("PASS Rust event value trace seam, reversal and drift refusal")
