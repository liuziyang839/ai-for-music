import unittest
from acceptance_results import summarize_results


class AcceptanceStatusTests(unittest.TestCase):
    def test_pending_is_excluded_from_passes_and_failures(self):
        result = summarize_results({"host": {"passed": True},
                                    "real": {"status": "pending", "passed": None, "reason": "ARA2 plugin unavailable"}}, 2)
        self.assertEqual(result["summary"], {"passed": 1, "pending": 1, "failed": 0, "total": 2})
        self.assertIsNone(result["passed"])
        self.assertTrue(result["accepted"])

    def test_failure_survives_pending_case(self):
        result = summarize_results({"host": {"passed": False},
                                    "real": {"status": "pending", "passed": None, "reason": "ARA2 plugin unavailable"}}, 2)
        self.assertEqual(result["summary"]["failed"], 1)
        self.assertFalse(result["passed"])
        self.assertFalse(result["accepted"])

    def test_pending_cannot_hide_a_boolean_result(self):
        for value in [True, False]:
            with self.assertRaises(ValueError):
                summarize_results({"real": {"status": "pending", "passed": value, "reason": "unavailable"}})

    def test_pending_needs_a_reason(self):
        with self.assertRaises(ValueError):
            summarize_results({"real": {"status": "pending", "passed": None}})

    def test_incomplete_run_is_not_accepted(self):
        result = summarize_results({"host": {"passed": True}}, 2)
        self.assertFalse(result["complete"])
        self.assertFalse(result["accepted"])

    def test_all_passes_retain_boolean_success(self):
        self.assertTrue(summarize_results({"host": {"passed": True}}, 1)["passed"])
