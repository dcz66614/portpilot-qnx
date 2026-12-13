"""Unit and golden tests for PortPilot. Run: python3 -m unittest discover -s tests"""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from portpilot.lexer import lex, splice
from portpilot.scanner import load_rules, scan_path, scan_text
from portpilot.toolchains import generate

RULES = load_rules()
BY_ID = {rule.id: rule for rule in RULES}


def rule_ids(source, filename="x.c"):
    return [finding.rule_id for finding in scan_text(source, filename, RULES)]


class LexerTests(unittest.TestCase):
    def test_comments_and_strings_do_not_match(self):
        source = (
            "// epoll_create1(EPOLL_CLOEXEC);\n"
            "/* eventfd(0, 0); */\n"
            'const char *s = "timerfd_create(CLOCK_MONOTONIC, 0)";\n'
            "int main(void) { return 0; }\n"
        )
        self.assertEqual(rule_ids(source), [])

    def test_real_call_matches_with_line_number(self):
        source = "int f(void) {\n    return epoll_create1(0);\n}\n"
        findings = scan_text(source, "x.c", RULES)
        self.assertEqual([f.rule_id for f in findings], ["API-EPOLL"])
        self.assertEqual(findings[0].line, 2)

    def test_line_splice_keeps_original_line(self):
        source = "int f(void) { return epoll_cre\\\nate1(0); }\n"
        findings = scan_text(source, "x.c", RULES)
        self.assertEqual([f.rule_id for f in findings], ["API-EPOLL"])
        self.assertEqual(findings[0].line, 1)

    def test_include_scope(self):
        source = "#include <sys/epoll.h>\n#include <stdio.h>\n"
        self.assertIn("HDR-EPOLL", rule_ids(source))

    def test_proc_literal_scope(self):
        source = 'FILE *f = fopen("/proc/self/status", "r");\n'
        self.assertIn("FS-PROC", rule_ids(source))

    def test_member_access_is_not_a_call(self):
        source = "int f(void) { return obj->epoll_wait(); }\n"
        self.assertNotIn("API-EPOLL", rule_ids(source))

    def test_member_access_across_comment_is_not_a_call(self):
        source = "int f(void) { return obj. /*x*/ clone(); }\n"
        self.assertNotIn("API-CLONE", rule_ids(source))

    def test_qualified_call_matches(self):
        source = "int f(void) { return ::epoll_wait(); }\n"
        self.assertIn("API-EPOLL", rule_ids(source))

    def test_comparison_before_call_matches(self):
        source = "int f(void) { return x > eventfd(0, 0); }\n"
        self.assertIn("API-EVENTFD", rule_ids(source))

    def test_include_after_multiline_comment(self):
        source = "#include /*a\nb*/ <sys/epoll.h>\n"
        self.assertIn("HDR-EPOLL", rule_ids(source))

    def test_include_after_bom(self):
        source = "\ufeff#include <sys/epoll.h>\n"
        self.assertIn("HDR-EPOLL", rule_ids(source))

    def test_adjacent_string_literals_join(self):
        source = 'FILE *f = fopen("/proc/" "self/status", "r");\n'
        self.assertIn("FS-PROC", rule_ids(source))


class RuleDatabaseTests(unittest.TestCase):
    def test_rule_count_and_uniqueness(self):
        self.assertGreaterEqual(len(RULES), 40)
        self.assertEqual(len(BY_ID), len(RULES))

    def test_every_rule_has_actionable_text(self):
        for rule in RULES:
            self.assertTrue(rule.why.strip(), rule.id)
            self.assertTrue(rule.fix.strip(), rule.id)
            self.assertTrue(rule.reference.strip(), rule.id)

    def test_io_pkt_rule(self):
        self.assertIn("NET-IOPKT", rule_ids('const char *s = "io-pkt-v6-hc";\n'))
        self.assertEqual(BY_ID["NET-IOPKT"].severity, "blocker")

    def test_build_scope(self):
        findings = scan_text("LDLIBS = -lpthread -lrt\n", "Makefile", RULES)
        self.assertIn("BUILD-LIBS", [f.rule_id for f in findings])

    def test_gettid_is_info_not_blocker(self):
        findings = scan_text("int f(void) { return gettid(); }\n", "x.c", RULES)
        self.assertEqual([f.rule_id for f in findings], ["API-GETTID"])
        self.assertEqual(findings[0].severity, "info")
        self.assertIn("API-TID", rule_ids("int f(void) { return syscall(SYS_gettid); }\n"))

    def test_sendfile_spellings(self):
        self.assertIn("NET-SENDFILE", rule_ids("int f(void) { return sendfile(1, 2, 0, 3); }\n"))
        self.assertIn("NET-SENDFILE", rule_ids("int f(void) { return sendfile64(1, 2, 0, 3); }\n"))
        self.assertNotIn("NET-SENDFILE", rule_ids("int f(void) { return sendfile6(1); }\n"))

    def test_npm_text_is_not_io_pkt(self):
        self.assertNotIn("NET-IOPKT", rule_ids('const char *s = "npm-install";\n'))
        self.assertIn("NET-IOPKT", rule_ids('const char *s = "npm-tcpip.so";\n'))

    def test_cmake_quoted_hash_and_bracket_comment(self):
        commented = 'set(X "a#b") # -lpthread\n#[[ -lrt ]]\n'
        ids = [f.rule_id for f in scan_text(commented, "CMakeLists.txt", RULES)]
        self.assertNotIn("BUILD-LIBS", ids)
        quoted = 'set(Y "-lrt")\n'
        ids = [f.rule_id for f in scan_text(quoted, "CMakeLists.txt", RULES)]
        self.assertIn("BUILD-LIBS", ids)

    def test_clean_posix_code_is_quiet(self):
        source = (
            "#include <poll.h>\n#include <stdio.h>\n"
            "int main(void) { struct pollfd p = {0, POLLIN, 0};"
            " return poll(&p, 1, 0) < 0; }\n"
        )
        ids = rule_ids(source)
        self.assertNotIn("API-EPOLL", ids)
        severities = {BY_ID[i].severity for i in ids}
        self.assertNotIn("blocker", severities)


class GoldenSampleTests(unittest.TestCase):
    def test_linux_sample_blockers(self):
        findings, scanned = scan_path(ROOT / "samples" / "linux-epoll-server", RULES)
        ids = {f.rule_id for f in findings}
        self.assertGreater(scanned, 0)
        for expected in ("HDR-EPOLL", "API-EPOLL", "API-EVENTFD", "API-TIMERFD",
                         "API-SIGNALFD", "FS-PROC", "GNU-BACKTRACE", "HDR-EXECINFO"):
            self.assertIn(expected, ids, expected)

    def test_ported_sample_has_no_blockers(self):
        findings, _ = scan_path(ROOT / "samples" / "qnx-ported-server", RULES)
        blockers = [f for f in findings if f.severity == "blocker"]
        self.assertEqual(blockers, [], blockers)


class ToolchainTests(unittest.TestCase):
    def test_cmake_generation_is_deterministic(self):
        with tempfile.TemporaryDirectory() as tmp:
            first = generate("cmake", Path(tmp)).read_text(encoding="utf-8")
            with self.assertRaises(ValueError):
                generate("cmake", Path(tmp))
            second = generate("cmake", Path(tmp), overwrite=True).read_text(encoding="utf-8")
            self.assertEqual(first, second)
            self.assertIn("gcc_nto", first)
            self.assertIn("QNX_HOST", first)

    def test_make_generation(self):
        with tempfile.TemporaryDirectory() as tmp:
            text = generate("make", Path(tmp)).read_text(encoding="utf-8")
            self.assertIn("qcc", text)
            self.assertIn("-lsocket", text)


class CliTests(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run(
            [sys.executable, "-m", "portpilot", *args],
            cwd=ROOT, capture_output=True, text=True, timeout=60)

    def test_json_output_schema(self):
        result = self.run_cli("scan", "samples/linux-epoll-server", "--format", "json")
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertEqual(payload["target"], "QNX SDP 8.0")
        self.assertGreater(payload["summary"]["counts"]["blocker"], 0)
        for finding in payload["findings"]:
            self.assertIn(finding["rule_id"], BY_ID)

    def test_fail_on_blocker_exit_code(self):
        result = self.run_cli("scan", "samples/linux-epoll-server", "--fail-on", "blocker")
        self.assertEqual(result.returncode, 1)
        result = self.run_cli("scan", "samples/qnx-ported-server", "--fail-on", "blocker")
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_rules_command(self):
        result = self.run_cli("rules")
        self.assertEqual(result.returncode, 0)
        self.assertIn("API-EPOLL", result.stdout)

    def test_missing_path_is_usage_error(self):
        result = self.run_cli("scan", "does-not-exist")
        self.assertEqual(result.returncode, 2)

    def test_report_path_cannot_overwrite_source(self):
        result = self.run_cli("scan", "samples/linux-epoll-server",
                              "--out", "samples/linux-epoll-server/server.c")
        self.assertEqual(result.returncode, 2)
        self.assertIn("refusing to overwrite", result.stderr)

    def test_json_includes_rule_metadata(self):
        result = self.run_cli("scan", "samples/linux-epoll-server", "--format", "json")
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertIn("API-EPOLL", payload["rules"])
        self.assertIn("fix", payload["rules"]["API-EPOLL"])


if __name__ == "__main__":
    unittest.main()
