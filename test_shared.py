"""Small failure fixtures: no access to workbench data, sockets or the compiler."""
import tempfile
import unittest
from pathlib import Path
import verify_shared as shared


class ImportTests(unittest.TestCase):
    def setUp(self):
        self.doc = dict(seed=42, status="PASS", simulated=True, devices=3,
                        scenario="three-device-fault-recovery", repeat_verified=True,
                        remaining_reservations=0, steps=[])
        for robot in "abcac":
            for action, state in zip(shared.ACTIONS, shared.STATES):
                self.doc["steps"].append(dict(robot="robot-"+robot, task="task-"+robot, action=action,
                                              actual=state, expected=state, passed=True,
                                              time_ms=len(self.doc["steps"])))
        for i in range(20, 62):
            self.doc["steps"].append(dict(action="other", actual="ok", expected="ok", passed=True, time_ms=i))

    def test_complete(self):
        self.assertEqual(len(shared.windows(42, self.doc)), 5)

    def test_wrong_task(self):
        self.doc["steps"][3]["task"] = "task-c"
        with self.assertRaisesRegex(ValueError, "stop group"):
            shared.windows(42, self.doc)

    def test_out_of_order(self):
        self.doc["steps"][2]["time_ms"] = 5
        with self.assertRaisesRegex(ValueError, "unsorted"):
            shared.windows(42, self.doc)

    def test_ack_as_confirmation(self):
        self.doc["steps"][2].update(expected="PAUSED", actual="PAUSED")
        with self.assertRaisesRegex(ValueError, "stop group"):
            shared.windows(42, self.doc)

    def test_modified_summary(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root/shared.CLEAN).mkdir()
            (root/shared.CLEAN/"summary.json").write_text('{"status":"PASS"}')
            with self.assertRaisesRegex(ValueError, "SHA256 mismatch"):
                shared.inputs(root, root/"build")
            self.assertFalse((root/"build").exists())


if __name__ == "__main__":
    unittest.main()
