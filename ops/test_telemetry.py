import json
import unittest
from telemetry_monitor import Observations


def payload(**kwargs):
    msg=dict(device="sim5",seat="seatA",generation=1,sequence=3,
             owner=1,stopped=0,reason=0,last_cmd_seq=3)
    msg.update(kwargs)
    return json.dumps(msg)


class MonitorTests(unittest.TestCase):
    def setUp(self):
        self.obs=Observations(2)
        self.assertTrue(self.obs.ingest(payload(),0)["online"])

    def test_expiry_is_once_no_claim_of_physical_stop(self):
        self.assertFalse(list(self.obs.expire(2)))
        event,=list(self.obs.expire(2.01))
        self.assertFalse(event["online"])
        self.assertIsNone(event["owner"])
        self.assertIsNone(event["stopped"])
        self.assertFalse(list(self.obs.expire(10)))

    def test_reordered_packets_never_extend_deadline(self):
        for n in [3,2,1]:
            self.assertIsNone(self.obs.ingest(payload(sequence=n),1.99))
        self.assertEqual(len(list(self.obs.expire(2.01))),1)

    def test_new_connection(self):
        self.assertTrue(self.obs.ingest(payload(generation=2,sequence=1,owner=0),.5)["online"])
        self.assertIsNone(self.obs.ingest(payload(sequence=500),1))
        self.assertIsNone(self.obs.ingest(payload(generation=2,sequence=2),.4))

    def test_no_timestamp_reuse(self):
        list(self.obs.expire(3))
        self.assertIsNone(self.obs.ingest(payload(),4))
        self.assertTrue(self.obs.ingest(payload(sequence=4),5)["online"])

    def test_isolation(self):
        self.obs.ingest(payload(seat="seatB",owner=0),1)
        self.assertEqual([x["seat"] for x in self.obs.expire(2.5)],["seatA"])
        self.assertEqual(self.obs.live,{("sim5","seatB")})

    def test_corrupt_does_not_refresh(self):
        invalid=[None, "{}", "{", "x"*769, payload(device="another"),payload(seat=[]),
                 payload(sequence=0),payload(generation=True),payload(last_cmd_seq=-1),
                 payload(sequence=2**32),payload(stopped=3),payload(extra=3)]
        for raw in invalid:
            self.assertIsNone(self.obs.ingest(raw,1.9))
        self.assertEqual(self.obs.rejected,len(invalid))
        self.assertEqual(len(list(self.obs.expire(2.1))),1)


if __name__=="__main__":
    unittest.main()
