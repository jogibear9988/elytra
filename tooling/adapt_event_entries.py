#!/usr/bin/env python3
"""Adapt native entries and handler-map addresses without replacing algorithms."""

import argparse
import json
import re
from pathlib import Path

# Exact address/scope seams, not copies of the event-handler algorithms.
STORAGE_EDITS = (
    (
        "    set_embedder_flags(embedder_flags() | RustFFI::WRAPPABLE_IS_EVENT_TARGET_THAT_IS_NO_NODE);",
        "    set_embedder_flags(embedder_flags() | RustFFI::WRAPPABLE_IS_EVENT_TARGET_THAT_IS_NO_NODE);\n"
        "    // Firefly's listener ownership gate also observes targets with no native steps.\n"
        "    set_event_target_core_flag(RustFFI::EVENT_TARGET_HAS_EVENT_LISTENER_LIST_CHANGED_STEPS);",
        1,
    ),
    (
        "EventTarget::EventTarget(RustMadePrefix)\n"
        "    : GCAllocatedWrappable(EmbedderTypeIdIsWritten {})\n{\n}",
        "EventTarget::EventTarget(RustMadePrefix)\n"
        "    : GCAllocatedWrappable(EmbedderTypeIdIsWritten {})\n{\n"
        "    set_event_target_core_flag(RustFFI::EVENT_TARGET_HAS_EVENT_LISTENER_LIST_CHANGED_STEPS);\n}",
        1,
    ),
    (
        "    event_listener_list_changed();",
        "    event_listener_list_changed();\n"
        "    // This Rust callback observes a mutable listener after adding or removing it.\n"
        "    Firefly::Callbacks::listener_changed(*this, const_cast<DOMEventListener&>(listener));",
        1,
    ),
    (
        "error_information.error",
        "TRY(Firefly::EventValues::read(callback.associated_realm(), event, error_information.error))",
        1,
    ),
    (
        "JS::Realm& realm = event_handler_listener_realm(*this, event_handler);",
        "JS::Realm& realm = Firefly::Handlers::listener_realm(*this, event_handler_listener_realm(*this, event_handler));",
        1,
    ),
    (
        "auto& handler_map = ensure_data().event_handler_map;",
        "auto& handler_map = Firefly::Handlers::select_map(*this, ensure_data().event_handler_map);",
        2,
    ),
    (
        "auto& handler_map = event_target->ensure_data().event_handler_map;",
        "auto& handler_map = Firefly::Handlers::select_map(*event_target, event_target->ensure_data().event_handler_map);",
        2,
    ),
    (
        "visitor.visit(data->event_handler_map);",
        "visitor.visit(data->event_handler_map);\n    Firefly::Handlers::visit_maps(*this, visitor);",
        1,
    ),
    (
        "void EventTarget::element_event_handler_attribute_changed(Utf16FlyString const& local_name, Optional<Utf16String> const& value)\n{",
        "void EventTarget::element_event_handler_attribute_changed(Utf16FlyString const& local_name, Optional<Utf16String> const& value)\n{\n    Firefly::Handlers::PrincipalScope firefly_principal_scope(vm());",
        1,
    ),
    (
        "void EventTarget::erase_all_event_listeners_and_handlers()\n{",
        "void EventTarget::erase_all_event_listeners_and_handlers()\n{\n    Firefly::Handlers::PrincipalScope firefly_principal_scope(vm());\n    Firefly::Handlers::clear_maps(*this);",
        1,
    ),
)
ENTRIES = {
    "invoke_event_listener": "JS::Completion",
    "invoke_event_handler": "JS::Completion",
    "report_exception_for_callback": "void",
}


def adapt(text):
    for name, result_type in ENTRIES.items():
        pattern = re.compile(r"^" + re.escape(result_type) + " " + name + r"(?=\()", re.MULTILINE)
        text, count = pattern.subn(result_type + " firefly_original_" + name, text)
        if count != 1:
            raise ValueError(f"Expected exactly one {name} definition; review upstream entry")
    for original, replacement, expected in STORAGE_EDITS:
        if text.count(original) != expected:
            raise ValueError("Review upstream handler storage seam: " + original)
        text = text.replace(original, replacement)
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    source = args.source.resolve()
    original = source.read_bytes().decode("utf-8")
    generated = (
        "// Generated entry-name adapter; do not edit.\n#line 1 "
        + json.dumps(str(source), ensure_ascii=False)
        + "\n"
        + adapt(original)
    )
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(generated.encode("utf-8"))


if __name__ == "__main__":
    main()
