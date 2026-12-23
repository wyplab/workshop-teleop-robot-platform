import json
import sqlite3
import subprocess
import tempfile
import unittest
from pathlib import Path

from journal import Journal, recover, locate, import_robot
from latency import pattern, parse, quantiles
from telemetry_monitor import Observations
from test_telemetry import payload
from soak import Progress


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)
        self.db=self.root/"events.db"

    def journal(self):
        j=Journal(self.db)
        self.addCleanup(j.close)
        return j

    def test_robot_log(self):
        log = self.root / "robot.log"
        line = ("[Robot robot01] stream=ON estop=0(NONE) cmd_rx=100/s "
                "v=-0.80 w=0.00 pan=0.0 tilt=0.0 seq=9 fps=25")
        log.write_text("other\n" + line + "\n" + line.replace("0(NONE)", "1(CTRL_LOST)"))
        self.assertEqual(import_robot(log, self.db), 2)
        with self.assertRaises(FileExistsError):
            import_robot(log, self.db)
        last, = self.journal().latest()
        self.assertEqual((last["device"], last["reason"], last["last_cmd_seq"], last["linear"]),
                         ("robot01", "CTRL_LOST", 9, -.8))

    def test_restart_invalidates_session(self):
        j=self.journal()
        self.assertIsNotNone(Observations(journal=j).ingest(payload(),1))
        j.close()
        j=self.journal()
        o=Observations(journal=j)
        self.assertEqual(o.live,set())
        state,=j.latest()
        self.assertFalse(state["online"])
        self.assertIsNone(state["stopped"])
        self.assertIsNone(state["owner"])
        self.assertIsNone(o.ingest(payload(sequence=999),10))
        self.assertIsNotNone(o.ingest(payload(generation=2,sequence=1),11))
        self.assertEqual(len(list(o.expire(14))),1)
        self.assertEqual(len(list(o.expire(16))),0)
        self.assertIsNone(o.ingest(payload(generation=1,sequence=1000),17))
        self.assertEqual(j.db.execute("select count(*) from observations").fetchone()[0],4)

    def test_failed_commit_does_not_advance(self):
        j=self.journal()
        o=Observations(journal=j)
        j.db.execute("PRAGMA query_only=ON")
        with self.assertRaises(sqlite3.OperationalError):o.ingest(payload(),1)
        self.assertEqual(o.accepted,0)
        self.assertFalse(o.live)
        j.db.execute("PRAGMA query_only=OFF")
        self.assertTrue(o.ingest(payload(),2))
        j.db.execute("PRAGMA query_only=ON")
        with self.assertRaises(sqlite3.OperationalError):list(o.expire(10))
        self.assertTrue(o.live)
        j.db.execute("PRAGMA query_only=OFF")
        self.assertEqual(len(list(o.expire(11))),1)

    def test_incremental_progress(self):
        p=self.root/"progress"
        p.write_bytes(b"frame=9\nframe=1")
        watch=Progress(p)
        self.assertEqual(watch.poll(),9)
        with p.open("ab") as fp:fp.write(b"00\r\n")
        self.assertEqual(watch.poll(),100)
        self.assertEqual(watch.poll(),100)
        self.assertEqual(watch.pos,p.stat().st_size)

    def test_clock(self):
        self.assertEqual(parse(pattern(440)),440)
        self.assertIsNone(parse(bytes(320*180)))
        self.assertEqual(quantiles(range(1,101)),{"p50":50,"p95":95,"p99":99})

    def test_real_clip_and_failed_rebinding(self):
        path=self.root/"capture.flv"
        subprocess.run(["ffmpeg","-v","error","-nostdin","-f","lavfi","-i",
                "testsrc2=size=320x180:rate=10","-t","3","-c:v","libx264",
                "-g","10","-tune","zerolatency","-threads","1",str(path)],check=True,timeout=20)
        full=path.read_bytes()
        path.write_bytes(full[:-7])
        index=recover(path)
        self.assertEqual(path.read_bytes(),full[:-7])
        with self.assertRaises(FileExistsError):recover(path)
        j=self.journal()
        Observations(journal=j).ingest(payload(),1)
        clip=j.bind(1,index,1650)
        self.assertEqual(clip["keyframe_ms"],1000)
        with self.assertRaises(sqlite3.IntegrityError):j.bind(1,index,1700)
        with self.assertRaises(sqlite3.IntegrityError):j.bind(900,index,1700)
        self.assertEqual(j.clip(1),clip)
        frame=subprocess.check_output(["ffmpeg","-v","error","-ss","1","-i",str(path),
              "-frames:v","1","-f","rawvideo","-pix_fmt","gray","-"],timeout=15)
        self.assertEqual(len(frame),320*180)
        with self.assertRaises(ValueError):locate(index,9000)
        path.write_bytes(full[:clip["offset"]+10])
        with self.assertRaises(ValueError):j.clip(1)

    def test_refuse_bad_index(self):
        index=self.root/"bad.idx"
        index.write_text("SEGMENT 0 0 999 ../not-local.flv\nKF 0 0 0 13\n")
        with self.assertRaises(ValueError):locate(index,50)
        index.write_text("SEGMENT 0 0 999 a.flv\nSEGMENT 1 900 1100 b.flv\n")
        with self.assertRaises(ValueError):locate(index,950)


if __name__=="__main__":
    unittest.main()
