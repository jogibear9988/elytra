"""Read exact listener-side AppContainer loopback blocks from the Windows Security log."""

from contextlib import contextmanager
import ctypes as C
from datetime import datetime, timedelta, timezone
import os
from pathlib import Path
import re
import subprocess
import time
from uuid import UUID
from xml.etree import ElementTree

CONNECTION = UUID("0cce9226-69ae-11d9-bed3-505054503030")
AUDIT_FAILURE = 2
WINDOWS_EPOCH = datetime(1601, 1, 1, tzinfo=timezone.utc)
EVENT = "{http://schemas.microsoft.com/win/2004/08/events/event}"


def system_tool(name):
    return str(Path(os.environ["SystemRoot"]) / "System32" / name)


def connection_audit_mask():
    class Policy(C.Structure):
        _fields_ = [
            ("subcategory", C.c_ubyte * 16),
            ("information", C.c_ulong),
            ("category", C.c_ubyte * 16),
        ]

    security = C.WinDLL("advapi32", use_last_error=True)
    query = security.AuditQuerySystemPolicy
    query.argtypes = [C.c_void_p, C.c_ulong, C.POINTER(C.POINTER(Policy))]
    query.restype = C.c_ubyte
    free = security.AuditFree
    free.argtypes = [C.c_void_p]
    free.restype = None
    guid = (C.c_ulong * 4).from_buffer_copy(CONNECTION.bytes_le)
    result = C.POINTER(Policy)()
    if not query(C.byref(guid), 1, C.byref(result)):
        raise C.WinError(C.get_last_error())
    try:
        if not result or bytes(result.contents.subcategory) != CONNECTION.bytes_le:
            raise RuntimeError("Unexpected Filtering Platform Connection audit record")
        return result.contents.information
    finally:
        free(result)


def set_failure(enabled):
    subprocess.run(
        [
            system_tool("auditpol.exe"),
            "/set",
            f"/subcategory:{{{CONNECTION}}}",
            "/failure:enable" if enabled else "/failure:disable",
        ],
        check=True,
        timeout=10,
    )


def audit_flags(mask):
    # AuditQuerySystemPolicy can return UNCHANGED or NONE with no auditing bits.
    # Auditpol restores the effective flags and may normalize this representation.
    if mask in (0, 4):
        return 0
    if mask not in (1, 2, 3):
        raise RuntimeError(f"Unexpected connection audit mask {mask:#x}")
    return mask


@contextmanager
def failure_audit():
    original_mask = connection_audit_mask()
    original = audit_flags(original_mask)
    if original & AUDIT_FAILURE:
        yield
        return
    expected = (original & 1) | AUDIT_FAILURE
    try:
        set_failure(True)
        if audit_flags(connection_audit_mask()) != expected:
            raise RuntimeError("Filtering Platform Connection audit enablement was not retained")
        yield
    finally:
        current = audit_flags(connection_audit_mask())
        if current == expected:
            set_failure(False)
        elif current != original:
            raise RuntimeError("Filtering Platform Connection audit settings drifted")
        restored_mask = connection_audit_mask()
        if audit_flags(restored_mask) != original:
            raise RuntimeError("Filtering Platform Connection audit settings were not restored")
        print(
            f"Verified Filtering Platform Connection audit restoration ({original_mask:#x} to {restored_mask:#x})"
        )


def filetime(value):
    match = re.fullmatch(r"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)(?:\.(\d{1,7}))?Z", value)
    if not match:
        raise ValueError("Invalid Security event UTC timestamp")
    seconds = (datetime.fromisoformat(match[1] + "+00:00") - WINDOWS_EPOCH) // timedelta(seconds=1)
    return seconds * 10_000_000 + int((match[2] or "").ljust(7, "0"))


def loopback_record(xml, listener_pid, listener_image, source_port, destination_port, armed, exit):
    root = ElementTree.fromstring(xml)
    if root.tag != "Events" or len(root) > 8:
        raise ValueError("Unexpected or excessive Security event records")
    fields = {
        "ProcessID": str(listener_pid),
        "Direction": "%%14592",  # Inbound at the actual listener.
        "SourceAddress": "127.0.0.1",
        "DestAddress": "127.0.0.1",
        "SourcePort": str(source_port),
        "DestPort": str(destination_port),
        "Protocol": "6",
        "FilterOrigin": "AppContainer Loopback",
        "IsLoopback": "%%1825",
    }
    for event in root.findall(EVENT + "Event"):
        system = event.find(EVENT + "System")
        if system is None or system.findtext(EVENT + "EventID") != "5157":
            continue
        provider = system.find(EVENT + "Provider")
        recorded = system.find(EVENT + "TimeCreated")
        if (
            provider is None
            or provider.get("Name") != "Microsoft-Windows-Security-Auditing"
            or recorded is None
        ):
            continue
        ticks = filetime(recorded.get("SystemTime", ""))
        if not armed <= ticks <= exit:
            continue
        nodes = event.findall(f"{EVENT}EventData/{EVENT}Data")
        values = {item.get("Name"): item.text for item in nodes}
        if len(values) != len(nodes) or any(values.get(k) != v for k, v in fields.items()):
            continue
        if (values.get("Application") or "").casefold() != listener_image.casefold():
            continue
        filter_id = values.get("FilterRTID") or ""
        record_id = system.findtext(EVENT + "EventRecordID") or ""
        if not re.fullmatch(r"[1-9][0-9]{0,19}", filter_id) or not re.fullmatch(
            r"[1-9][0-9]{0,19}", record_id
        ):
            continue
        return {"recordId": int(record_id), "filter": filter_id, "timestamp": str(ticks)}
    return None


def query_loopback_record(listener_pid, listener_image, source_port, destination_port, armed, exit):
    # Let the OS narrow and bound the read, then recheck the complete tuple and lifetime in XML.
    xpath = (
        "*[System[EventID=5157 and TimeCreated[timediff(@SystemTime) <= 60000]] and EventData["
        f"Data[@Name='ProcessID']='{listener_pid}' and Data[@Name='SourcePort']='{source_port}'"
        f" and Data[@Name='DestPort']='{destination_port}']]"
    )
    command = [
        system_tool("wevtutil.exe"),
        "qe",
        "Security",
        f"/q:{xpath}",
        "/f:xml",
        "/e:Events",
        "/rd:true",
        "/c:9",
        "/uni:true",
    ]
    for attempt in range(4):
        if attempt:
            time.sleep(0.25)
        output = subprocess.run(command, capture_output=True, timeout=5, check=True).stdout
        if len(output) > 65536:
            raise ValueError("Security event output exceeded budget")
        xml = output.decode("utf-16-le").lstrip("\ufeff")
        record = loopback_record(
            xml, listener_pid, listener_image, source_port, destination_port, armed, exit
        )
        if record is not None:
            return record
    return None
