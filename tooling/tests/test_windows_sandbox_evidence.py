#!/usr/bin/env python3
"""Platform-independent negative controls for the native sandbox report verifier."""

import unittest
from unittest.mock import patch

import _windows_sandbox_audit as audit
from _windows_sandbox_audit import filetime, loopback_record
from test_windows_sandbox import network_evidence


class NetworkEvidenceTests(unittest.TestCase):
    def report(self, operation="WSAPoll timeout", error=10060, status=0, capability=0):
        return {
            "networkOperation": operation,
            "networkError": error,
            "networkPolicyStatus": status,
            "networkPolicyError": capability,
            "networkLocalPort": 45670,
            "networkDenied": True,
        }

    def verify(self, report, exit_code=0):
        # Empty kernel events cannot rescue a missing/invalid diagnosis. This
        # suite retains direct child evidence controls; the WFP source suite
        # separately checks the fully attributed parent-kernel branch.
        child = {"pid": 1234, "creationTicks": 100}
        kernel = {"retainedIdentity": True, "pid": 1234, "birth": "100", "events": []}
        return network_evidence(report, kernel, child, 45671, exit_code)

    def test_exact_policy_diagnoses(self):
        for capability in (1, 2, 3):
            self.assertIn("OS capability-policy", self.verify(self.report(capability=capability)))

    def test_observed_access_denial(self):
        for operation in ("WSASocket", "connect", "SO_ERROR"):
            self.assertIn("observed", self.verify(self.report(operation, 10013)))

    def test_timeout_without_valid_diagnosis_fails(self):
        for capability in (0, 4, 255):
            with self.assertRaises(AssertionError):
                self.verify({**self.report(capability=capability), "networkDenied": False}, 2)
        for status in (5, 126, 127):  # Denied, missing library, missing procedure.
            for capability in (1, 2, 3):
                with self.assertRaises(AssertionError):
                    self.verify(self.report(status=status, capability=capability))

    def test_only_unresolved_socket_attempt_uses_security_audit(self):
        child = {"pid": 1234, "creationTicks": 100}
        kernel = {
            "retainedIdentity": True,
            "pid": 1234,
            "birth": "100",
            "armed": "110",
            "exit": "120",
            "events": [],
        }
        calls = []

        def observe(*args):
            calls.append(args)
            return {"recordId": 42}

        pending = {**self.report(), "networkDenied": False}
        self.assertIn("listener-side", network_evidence(pending, kernel, child, 45671, 2, observe))
        self.assertEqual(calls, [(45670, 45671, 110, 120)])
        for invalid in (
            self.report("connect", 0),
            self.report("SO_ERROR", 10061),
            {**self.report(), "networkDenied": False, "networkLocalPort": 0},
        ):
            with self.assertRaises(AssertionError):
                network_evidence(invalid, kernel, child, 45671, 2, observe)
        self.assertEqual(len(calls), 1)

    def test_socket_success_or_other_failure_never_passes(self):
        for operation, error in (
            ("connect", 0),
            ("SO_ERROR", 0),
            ("SO_ERROR", 10061),
            ("WSAPoll failed", 10060),
        ):
            for capability in (1, 2, 3):
                with self.assertRaises(AssertionError):
                    self.verify(self.report(operation, error, capability=capability))


class ConnectionAuditTests(unittest.TestCase):
    def test_disabled_audit_may_be_normalized_by_windows(self):
        with (
            patch.object(audit, "connection_audit_mask", side_effect=[0, 2, 2, 4]),
            patch.object(audit, "set_failure") as write,
            audit.failure_audit(),
        ):
            write.assert_called_once_with(True)
        self.assertEqual([call.args for call in write.call_args_list], [(True,), (False,)])

    def test_unknown_audit_mask_is_rejected_before_mutation(self):
        with (
            patch.object(audit, "connection_audit_mask", return_value=8),
            patch.object(audit, "set_failure") as write,
            self.assertRaisesRegex(RuntimeError, "audit mask 0x8"),
            audit.failure_audit(),
        ):
            self.fail("Unexpected audit mode admitted")
        write.assert_not_called()

    def test_existing_failure_audit_needs_no_write(self):
        with (
            patch.object(audit, "connection_audit_mask", return_value=2),
            patch.object(audit, "set_failure") as write,
            audit.failure_audit(),
        ):
            write.assert_not_called()

    def test_restore_failure_flag_when_the_probe_raises(self):
        masks = [1, 3, 3, 1]
        with (
            patch.object(audit, "connection_audit_mask", side_effect=masks),
            patch.object(audit, "set_failure") as write,
            self.assertRaisesRegex(ValueError, "probe failed"),
            audit.failure_audit(),
        ):
            raise ValueError("probe failed")
        self.assertEqual([call.args for call in write.call_args_list], [(True,), (False,)])

    def test_audit_drift_is_an_error_and_leaves_other_settings_alone(self):
        with (
            patch.object(audit, "connection_audit_mask", side_effect=[4, 2, 3]),
            patch.object(audit, "set_failure") as write,
            self.assertRaisesRegex(RuntimeError, "audit settings drifted"),
            audit.failure_audit(),
        ):
            write.assert_called_once_with(True)
        write.assert_called_once_with(True)


class ListenerSecurityRecordTests(unittest.TestCase):
    def test_only_exact_live_listener_and_child_tuple(self):
        image = r"\device\harddiskvolume4\program files\python314\python.exe"
        timestamp = "2026-12-01T14:00:00.1234567Z"
        ticks = filetime(timestamp)
        fields = {
            "ProcessID": "12392",
            "Application": image,
            "Direction": "%%14592",
            "SourceAddress": "127.0.0.1",
            "SourcePort": "63588",
            "DestAddress": "127.0.0.1",
            "DestPort": "63587",
            "Protocol": "6",
            "FilterOrigin": "AppContainer Loopback",
            "FilterRTID": "91508",
            "IsLoopback": "%%1825",
        }
        data = "".join(f'<Data Name="{key}">{value}</Data>' for key, value in fields.items())
        xml = f"""<Events><Event xmlns="http://schemas.microsoft.com/win/2004/08/events/event">
        <System><Provider Name="Microsoft-Windows-Security-Auditing"/><EventID>5157</EventID>
        <TimeCreated SystemTime="{timestamp}"/><EventRecordID>42</EventRecordID></System>
        <EventData>{data}</EventData></Event></Events>"""

        def match(record, start=ticks, stop=ticks):
            return loopback_record(record, 12392, image.upper(), 63588, 63587, start, stop)

        self.assertEqual(match(xml), {"recordId": 42, "filter": "91508", "timestamp": str(ticks)})
        self.assertIsNone(match(xml, ticks + 1, ticks + 2))
        self.assertIsNone(match(xml, ticks - 2, ticks - 1))
        for field, value in fields.items():
            actual = f'<Data Name="{field}">{value}</Data>'
            with self.subTest(field=field):
                self.assertIsNone(match(xml.replace(actual, "", 1)))
                self.assertIsNone(match(xml.replace(actual, actual + actual, 1)))
                self.assertIsNone(match(xml.replace(actual, f'<Data Name="{field}">0</Data>', 1)))
        self.assertIsNone(match(xml.replace("5157", "5156")))
        self.assertIsNone(match(xml.replace("Microsoft-Windows-Security-Auditing", "Other")))
        with self.assertRaises(ValueError):
            match(xml.removeprefix("<Events>").removesuffix("</Events>"))


if __name__ == "__main__":
    unittest.main()
