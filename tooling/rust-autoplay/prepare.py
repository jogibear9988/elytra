#!/usr/bin/env python3
"""Route exact pinned WebAudio leaves through reversible native autoplay edits.

Cargo retains its manifest, bindings and dependency graph. All uncomposed modules
continue to use upstream sources; no vendor source is changed.
"""

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import sys

# This script is also loaded by path by CPU policy tests; never depend on the
# caller's sys.path or import an unrelated package named "audio".
_audio_spec = importlib.util.spec_from_file_location(
    "_firefly_web_audio_composition", Path(__file__).with_name("audio.py")
)
_audio = importlib.util.module_from_spec(_audio_spec)
_audio_spec.loader.exec_module(_audio)
AUDIO_PINS, compose = _audio.PINS, _audio.compose
_ports_spec = importlib.util.spec_from_file_location(
    "_firefly_native_port_composition", Path(__file__).parent.parent / "rust-ports/observer.py"
)
_ports = importlib.util.module_from_spec(_ports_spec)
_ports_spec.loader.exec_module(_ports)
_permissions_spec = importlib.util.spec_from_file_location(
    "_firefly_notification_permission_composition",
    Path(__file__).parent.parent / "rust-permissions/notification.py",
)
_permissions = importlib.util.module_from_spec(_permissions_spec)
_permissions_spec.loader.exec_module(_permissions)
_events_spec = importlib.util.spec_from_file_location(
    "_firefly_event_values_composition", Path(__file__).parent.parent / "rust-events/compose.py"
)
_events = importlib.util.module_from_spec(_events_spec)
_events_spec.loader.exec_module(_events)


ROOT = Path(__file__).resolve().parents[2]
UPSTREAM = Path(os.environ.get("FIREFLY_LADYBIRD_RUST_SOURCE", ROOT / "vendor/ladybird"))
SOURCE = UPSTREAM / "Libraries/LibWeb/Bindings/Rust/src"
EVENT_BRIDGE = ROOT / "firefly/renderer-bridge/callbacks/events/EventValueBridge.rs"
DOM_MODULES = frozenset(
    """
    abort_controller abort_signal abstract_range attr character_data custom_event
    document document_fragment document_type dom_token_list element event
    event_target node processing_instruction range shadow_root text
""".split()
)
PREVIOUS_ROOT = "8e116fd348f75bf17778b67325db5d527dd1641e943169b03e115806dce33a80"
FILESYSTEM_ROOT = "94435afa788351f80d66a60cec865104bbcf447c6b97d0fcdcbe94dd8115af56"
HTML_ELEMENT_ROOT = "b93993cbf87498960e494b692e972f995e842576114bd8353eccd9eab94cc088"
HTML_FORM_ROOT = "0af80b51b7b7dffe670d17fc3aef6e1300a93e2af57615abcb9fe8a7ae5ac18e"
HTML_LABEL_ROOT = "91d53bc4c902be64990d138094df110ccd31c199b0c955f1a3991c7dfd4d38b3"
MATH_ML_ROOT = "50e111325de4bd0841440144b8f4887015697ef33e04fc76bddc8347b70ea011"
HTML_SELECTION_ROOT = "950b685f4f1fbac5056655f9ec31cf8f6bb38228e59b185c1409fe29930178d1"
HTML_FORM_SUBMISSION_ROOT = "52f1874c0776eace168f38a8d1833e272c2322b86ac8fcbac039b256a69828e7"
HTML_POPOVER_ROOT = "9025e44814bacbbc36d5660d00b2f636f3327812a37c5996435d754b741b0ae4"
HTML_DIALOG_ROOT = "6e3bd11c01d5133d58db8dbb8cf9cb27eebd62e93ffb1820eefede0526ecd5dd"
PINS = {
    "lib.rs": (PREVIOUS_ROOT, FILESYSTEM_ROOT, MATH_ML_ROOT),
    "web_audio/mod.rs": "bfcbe81444c74d578d7861d711486534fe3c043e32b7895d51849e4084963b0e",
    **{f"web_audio/{name}": digest for name, digest in AUDIO_PINS.items()},
    # Both upstream source-start paths must continue to call AudioContext's gate.
    "web_audio/audio_scheduled_source_node.rs": "3467495ebdbb9dae2b18d86924eff3cfc37e6885df41b695dad345c2daf876e1",
    "web_audio/audio_buffer_source_node.rs": "9cb7c08523364347bf19db2283a201875b9ed7492f67bd659ad6761b7e26df42",
    **_ports.PINS,
    "html/mod.rs": (
        _ports.PINS["html/mod.rs"],
        HTML_ELEMENT_ROOT,
        HTML_FORM_ROOT,
        HTML_LABEL_ROOT,
        HTML_SELECTION_ROOT,
        HTML_FORM_SUBMISSION_ROOT,
        HTML_POPOVER_ROOT,
        HTML_DIALOG_ROOT,
    ),
    **_permissions.PINS,
    **_events.PINS,
    "dom/mod.rs": _events.DOM_PIN,
}
ROOT_MODULES = frozenset(
    """
    rust_demangle rust_panic ak_format animations ffi_test_stubs bindings canvas_2d clipboard compositor_connection
    compression content_security_policy cookie_store credential_management crypto css dom domurl encoding event_timing
    encrypted_media_extensions fetch file_api gamepad geolocation geometry high_resolution_time html indexed_db internals largest_contentful_paint
    media_capture media_source_extensions navigation_timing notifications_api paint_timing performance_timeline permissions permissions_api permissions_policy picture_in_picture platform
    request_idle_callback resource_timing server_timing speech storage_api streams svg trusted_types ui_events
    url_pattern user_timing web_assembly web_authentication web_gl web_locks web_vtt webidl webrtc xhr web_audio
    webgl_constants webgl_proxy webgl_wire_model
""".split()
)
AUDIO_MODULES = frozenset(
    """
    analyser_node audio_array audio_buffer audio_buffer_source_node audio_context
    audio_destination_node audio_listener audio_node audio_param audio_param_map
    audio_processing_event audio_scheduled_source_node audio_worklet_node
    audio_worklet_processor base_audio_context biquad_filter_node channel_merger_node
    channel_splitter_node constant_source_node convolver_node delay_node
    dynamics_compressor_node gain_node iir_filter_node media_element_audio_source_node
    media_stream_audio_destination_node media_stream_audio_source_node
    offline_audio_completion_event offline_audio_context oscillator_node panner_node
    periodic_wave script_processor_node stereo_panner_node wave_shaper_node
""".split()
)
HTML_MODULES = frozenset(
    """
    bar_prop before_unload_event broadcast_channel canvas_compositing canvas_draw_image
    canvas_draw_path canvas_fill_stroke_styles canvas_filters canvas_gradient canvas_image_data
    canvas_image_smoothing canvas_path canvas_path_drawing_styles canvas_pattern canvas_rect
    canvas_rendering_context2d canvas_rendering_context2d_settings canvas_settings
    canvas_shadow_styles canvas_state canvas_text canvas_text_drawing_styles canvas_transform
    color_stops command_event data_transfer data_transfer_item data_transfer_item_list
    dom_string_list dom_string_map drag_data_store drag_event error_event event_source exports
    form_data_event global_event_handlers hash_change_event html_data_list_element html_form_element
    html_legend_element html_map_element html_table_cell_element html_table_element
    html_table_row_element html_table_section_element html_title_element image_bitmap
    image_bitmap_rendering_context image_data media_error message_channel message_event message_port
    mime_type mime_type_array navigable navigation_current_entry_change_event navigation_type
    navigator numbers offscreen_canvas offscreen_canvas_rendering_context2d page_swap_event
    page_transition_event path2d plugin plugin_array pop_state_event port_channel
    predefined_color_space promise_rejection_event sanitizer sanitizer_configuration storage
    storage_event structured_serialize submit_event text_metrics text_track_cue toggle_event
    track_event video_playback_quality visibility_state visibility_state_entry window
    window_or_worker_global_scope
    """.split()
)


HTML_ELEMENT_MODULES = frozenset(
    {"html_base_element", "html_slot_element", "html_template_element"}
)
HTML_FORM_MODULES = frozenset(
    {
        "form_associated_element",
        "html_button_element",
        "html_field_set_element",
        "html_input_element",
        "html_object_element",
        "html_output_element",
        "html_select_element",
        "html_text_area_element",
    }
)

HTML_SELECTION_MODULES = frozenset(
    {
        "html_anchor_element",
        "html_area_element",
        "html_label_element",
        "html_meter_element",
        "html_option_element",
        "html_options_collection",
        "html_progress_element",
        "hyperlink_element_utils",
        "popover_target_attributes",
    }
)


def routed_modules(name, source_digest):
    """Route declarations from the reviewed crate layouts."""
    if name == "lib.rs":
        if source_digest == MATH_ML_ROOT:
            return ROOT_MODULES | {"file_system", "math_ml"}
        return ROOT_MODULES | ({"file_system"} if source_digest == FILESYSTEM_ROOT else set())
    if source_digest in {
        HTML_SELECTION_ROOT,
        HTML_FORM_SUBMISSION_ROOT,
        HTML_POPOVER_ROOT,
        HTML_DIALOG_ROOT,
    }:
        modules = HTML_MODULES | HTML_ELEMENT_MODULES | HTML_FORM_MODULES | HTML_SELECTION_MODULES
        if source_digest == HTML_DIALOG_ROOT:
            return modules | {"form_submission", "html_element", "html_dialog_element"}
        if source_digest == HTML_POPOVER_ROOT:
            return modules | {"form_submission", "html_element"}
        if source_digest == HTML_FORM_SUBMISSION_ROOT:
            return modules | {"form_submission"}
        return modules
    if source_digest == HTML_LABEL_ROOT:
        return HTML_MODULES | HTML_ELEMENT_MODULES | HTML_FORM_MODULES | {"html_label_element"}
    if source_digest == HTML_FORM_ROOT:
        return HTML_MODULES | HTML_ELEMENT_MODULES | HTML_FORM_MODULES
    if source_digest == HTML_ELEMENT_ROOT:
        return HTML_MODULES | HTML_ELEMENT_MODULES
    return HTML_MODULES


MODULE = re.compile(r'^(?:#\[path = "([^"\n]+)"\]\n)?((?:pub(?:\([^)]*\))? )?mod (\w+);)$', re.M)
FOOTER = "// Owned WebAudio routing build input: "


def digest(data):
    return hashlib.sha256(data).hexdigest()


def literal(path):
    value = str(path).replace("\\", "/")
    hashes = "#"
    while '"' + hashes in value:
        hashes += "#"
    return f'r{hashes}"{value}"{hashes}'


def module_source(original, base, expected, redirects):
    """Preserve every non-path byte and refuse unknown/ambiguous module routing."""
    if "#[path = r" in original or FOOTER in original:
        raise ValueError("Repeated WebAudio Rust module composition")
    seen, redirected, changes = set(), set(), []

    def replace(match):
        old_path, declaration, name = match.groups()
        if name in seen or name not in expected:
            raise ValueError(f"Unknown/duplicate WebAudio routing module: {name}")
        seen.add(name)
        target = (base / old_path).resolve() if old_path else base / name
        if not old_path:
            target = (
                target.with_suffix(".rs")
                if target.with_suffix(".rs").is_file()
                else target / "mod.rs"
            )
        target = target.resolve()
        if not target.is_file():
            raise ValueError(f"Missing upstream WebAudio routing module: {target}")
        # Explicit foo.rs paths change implicit child lookup. Such a module must
        # be a reviewed routing root itself; mod.rs retains its directory base.
        if (
            target.name not in {"mod.rs", "lib.rs"}
            and MODULE.search(target.read_text())
            and target not in redirects
        ):
            raise ValueError(f"Unreviewed nested Rust file-module routing: {target}")
        if target in redirects:
            redirected.add(target)
        selected = redirects.get(target, target)
        replacement = f"#[path = {literal(selected)}]\n{declaration}"
        changes.append((match.group(), replacement))
        return replacement

    generated = MODULE.sub(replace, original)
    if seen != set(expected) or redirected != set(redirects):
        raise ValueError("Missing/unknown WebAudio Rust module or redirect")
    restored = generated
    for before, after in reversed(changes):
        if restored.count(after) != 1:
            raise ValueError("Ambiguous WebAudio Rust module reversal")
        restored = restored.replace(after, before, 1)
    if restored != original:
        raise AssertionError("WebAudio routing changed bytes outside module paths")
    return generated


def input_fingerprint(inputs, chain, sources):
    """Bind actual generated routing/leaf bytes, not merely source paths or config."""
    manifest = {name: digest(data) for name, data in sources.items()}
    return digest(
        json.dumps({"inputs": inputs, "chain": chain, "sources": manifest}, sort_keys=True).encode()
    )


def prepare(output, driver, chain="", check=False):
    output, driver = output.resolve(), driver.absolute()
    inputs = {}
    for name, expected in PINS.items():
        path = SOURCE / name
        actual = digest(path.read_bytes())
        allowed = (expected,) if isinstance(expected, str) else expected
        if actual not in allowed:
            raise ValueError(f"Review pinned WebAudio source: {path}")
        inputs[str(path.resolve())] = actual
    for name in (
        "prepare.py",
        "driver.py",
        "Driver.cpp",
        "audio.py",
        "../rust-ports/observer.py",
        "../rust-permissions/notification.py",
        "../rust-events/compose.py",
    ):
        path = Path(__file__).parent / name
        inputs[str(path.resolve())] = digest(path.read_bytes())
    inputs[str(EVENT_BRIDGE.resolve())] = digest(EVENT_BRIDGE.read_bytes())
    root = module_source(
        (SOURCE / "lib.rs").read_text(),
        SOURCE,
        routed_modules("lib.rs", inputs[str((SOURCE / "lib.rs").resolve())]),
        {
            (SOURCE / "web_audio/mod.rs").resolve(): output / "web_audio.rs",
            (SOURCE / "notifications_api/mod.rs").resolve(): output / "notifications_api.rs",
            (SOURCE / "html/mod.rs").resolve(): output / "html.rs",
            (SOURCE / "dom/mod.rs").resolve(): output / "dom.rs",
            (SOURCE / "ffi_test_stubs.rs").resolve(): output / "ffi_test_stubs.rs",
        },
    )
    root += (
        f"\n#[cfg(not(test))]\n#[path = {literal(EVENT_BRIDGE.resolve())}]\n"
        "mod firefly_event_values;\n"
    )
    dom = module_source(
        (SOURCE / "dom/mod.rs").read_text(),
        SOURCE / "dom",
        DOM_MODULES,
        {(SOURCE / "dom/custom_event.rs").resolve(): output / "custom_event.rs"},
    )
    audio = module_source(
        (SOURCE / "web_audio/mod.rs").read_text(),
        SOURCE / "web_audio",
        AUDIO_MODULES,
        {(SOURCE / "web_audio" / name).resolve(): output / name for name in AUDIO_PINS},
    )
    html = module_source(
        (SOURCE / "html/mod.rs").read_text(),
        SOURCE / "html",
        routed_modules("html/mod.rs", inputs[str((SOURCE / "html/mod.rs").resolve())]),
        {
            (SOURCE / "html/message_port.rs").resolve(): output / "message_port.rs",
            (SOURCE / "html/error_event.rs").resolve(): output / "error_event.rs",
            (SOURCE / "html/message_event.rs").resolve(): output / "message_event.rs",
        },
    )
    notifications = module_source(
        (SOURCE / "notifications_api/mod.rs").read_text(),
        SOURCE / "notifications_api",
        frozenset({"notification", "notification_permission"}),
        {(SOURCE / "notifications_api/notification.rs").resolve(): output / "notification.rs"},
    )
    planned = {
        "dom.rs": dom.encode(),
        **{
            Path(name).name: _events.checked(
                (SOURCE / name).read_text(), pin, _events.RUST_EDITS[name]
            ).encode()
            for name, pin in _events.PINS.items()
        },
        "notifications_api.rs": notifications.encode(),
        "notification.rs": _permissions.compose(
            (SOURCE / "notifications_api/notification.rs").read_text()
        ).encode(),
        "html.rs": html.encode(),
        "message_port.rs": _ports.compose(
            "html/message_port.rs", (SOURCE / "html/message_port.rs").read_text()
        ).encode(),
        "ffi_test_stubs.rs": _permissions.compose_stubs(
            _ports.compose("ffi_test_stubs.rs", (SOURCE / "ffi_test_stubs.rs").read_text())
        ).encode(),
        "lib.rs": root.encode(),
        "web_audio.rs": audio.encode(),
        **{
            name: compose(name, (SOURCE / "web_audio" / name).read_text()).encode()
            for name in AUDIO_PINS
        },
    }
    provenance = input_fingerprint(inputs, chain, planned)
    planned["lib.rs"] += f"\n{FOOTER}{provenance}\n".encode()
    config = {
        "schema": 1,
        "kind": "firefly-rust-autoplay-driver",
        "original": str((SOURCE / "lib.rs").resolve()),
        "adapted": str(output / "lib.rs"),
        "driver": str(driver),
        "chain": chain,
        "files": inputs | {str(output / name): digest(data) for name, data in planned.items()},
    }
    planned["config.json"] = (json.dumps(config, indent=2) + "\n").encode()
    planned["DriverConfig.h"] = "".join(
        f"#define {key} {json.dumps(value, ensure_ascii=False)}\n"
        for key, value in {
            "FIREFLY_DRIVER_PYTHON": sys.executable,
            "FIREFLY_DRIVER_SCRIPT": str(Path(__file__).parent / "driver.py"),
            "FIREFLY_DRIVER_CONFIG": str(output / "config.json"),
        }.items()
    ).encode()
    # Validate the entire plan before touching any output, including check mode.
    if check:
        for name, data in planned.items():
            path = output / name
            if not path.is_file() or path.read_bytes() != data:
                raise ValueError(f"Generated WebAudio routing drift: {path}")
        return
    output.mkdir(parents=True, exist_ok=True)
    for name, data in planned.items():
        path = output / name
        if not path.exists() or path.read_bytes() != data:
            path.write_bytes(data)
    print("PASS pinned WebAudio Rust routing and reversible native admission edits")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--driver", required=True, type=Path)
    parser.add_argument("--chain", default="")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    prepare(args.output, args.driver, args.chain, args.check)
