import json
import os
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest
from unittest.mock import patch
import event_clip as clip

WS = clip.ROOT.parent/"企业级项目研发工作台"
WS = Path(os.environ.get("TELEOP_WORKSPACE", WS)).resolve()
BUNDLE = WS/"工程治理/证据/teleop-r3-20261213/release"
MEDIA = WS/clip.U8/"mediatrace"
KEY = ("task-1", "OBSTACLE_PAUSE", 902500)


class ClipTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.out = self.root/"out"
        self.row, self.sources = clip.lookup(BUNDLE/"shared.sqlite3", KEY)

    def test_gaps_are_not_ordinals(self):
        self.assertEqual(self.row, (2500, -4, 20, 29))
        self.assertEqual(clip.verify_media(MEDIA, self.sources, KEY, self.row), 4)

    def test_wrong_task(self):
        with self.assertRaisesRegex(ValueError, "no unique"):
            clip.export(BUNDLE, MEDIA, ("task-2", *KEY[1:]), self.out)
        self.assertFalse(self.out.exists())

    def test_wrong_time(self):
        with self.assertRaisesRegex(ValueError, "no unique"):
            clip.export(BUNDLE, MEDIA, (*KEY[:2], 902501), self.out)
        self.assertFalse(self.out.exists())

    def test_wrong_source(self):
        folder = self.root/"media"
        folder.mkdir()
        for f in ("events.tsv","manifest.tsv"):
            shutil.copyfile(MEDIA/f, folder/f)
        (folder/"source.avi").write_bytes(b"other session")
        with self.assertRaisesRegex(ValueError, "source mismatch"):
            clip.export(BUNDLE, folder, KEY, self.out)
        self.assertFalse(self.out.exists())

    def test_stale_or_shifted_index(self):
        bundle = self.root/"bundle"
        bundle.mkdir()
        for name in ("summary.json", "shared.sqlite3"):
            shutil.copyfile(BUNDLE/name, bundle/name)
        db = bundle/"shared.sqlite3"
        con = sqlite3.connect(db)
        try:
            with con:
                con.execute("UPDATE media_window SET first_ordinal=first_ordinal+1")
        finally:
            con.close()
        with self.assertRaisesRegex(ValueError, "invalid R3 bundle"):
            clip.export(bundle, MEDIA, KEY, self.out)
        summary = json.loads((bundle/"summary.json").read_bytes())
        summary["db_sha256"] = clip.sha(db)
        (bundle/"summary.json").write_text(json.dumps(summary), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "window mismatch"):
            clip.export(bundle, MEDIA, KEY, self.out)
        self.assertFalse(self.out.exists())

    def test_output_preserved(self):
        self.out.mkdir()
        f = self.out/"clip.avi"
        f.write_bytes(b"keep")
        with self.assertRaisesRegex(ValueError, "output exists"):
            clip.export(BUNDLE, MEDIA, KEY, self.out)
        self.assertEqual(f.read_bytes(), b"keep")

    def test_decode_failure_never_publishes(self):
        with patch.object(clip, "ffmpeg", side_effect=RuntimeError("decode failed")):
            with self.assertRaisesRegex(RuntimeError, "decode failed"):
                clip.export(BUNDLE, MEDIA, KEY, self.out)
        self.assertFalse(self.out.exists())

    def test_changed_frame(self):
        with self.assertRaisesRegex(ValueError, "decoded frame mismatch"):
            clip.validate(["a","b"], ["b","a"], 2)


if __name__ == "__main__":
    unittest.main()
