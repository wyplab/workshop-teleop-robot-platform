"""Receive-only ROS 2 status monitor. Never publishes robot commands."""
import json
import time

FIELDS=("device","seat","generation","sequence","owner","stopped","reason","last_cmd_seq")
KEYS={("sim5","seatA"),("sim5","seatB")}


def decode(raw):
    if not isinstance(raw,str) or len(raw)>768:
        raise ValueError("invalid payload")
    obj=json.loads(raw)
    if not isinstance(obj,dict) or set(obj)!=set(FIELDS):
        raise ValueError("invalid fields")
    key=obj["device"],obj["seat"]
    if not all(type(v) is str for v in key) or key not in KEYS:
        raise ValueError("unknown device/seat")
    for name in FIELDS[2:]:
        if type(obj[name]) is not int or not 0<=obj[name]<=0xffffffff:
            raise ValueError("bad integer: "+name)
    if (not obj["generation"] or not obj["sequence"] or obj["owner"]>1 or
            obj["stopped"]>1 or obj["reason"]>4):
        raise ValueError("invalid observation")
    return key,obj


class Observations:
    """Generation and sequence are observer-local, not a robot authorization."""
    def __init__(self,timeout=2.0,journal=None):
        if not 0<timeout<=3600:
            raise ValueError("timeout")
        self.timeout=timeout
        self.last={}
        self.live=set()
        self.rejected=0
        self.accepted=0
        self.journal=journal
        self.previous_session={}
        # Never restore an owner or infer physical state on restart.
        if journal:
            for row in journal.latest():
                key=row["device"],row["seat"]
                self.previous_session[key]=row["generation"]
                if row["online"]:
                    journal.save(dict(device=key[0],seat=key[1],generation=row["generation"],
                        sequence=row["sequence"],online=False,owner=None,stopped=None,reason="restart"))

    def ingest(self,raw,now):
        try:
            key,row=decode(raw)
        except (ValueError,RecursionError):
            self.rejected+=1
            return None
        if row["generation"]<=self.previous_session.get(key,0):
            self.rejected+=1
            return None
        if key in self.last:
            before,t=self.last[key]
            if now<t or (row["generation"],row["sequence"]) <= (before["generation"],before["sequence"]):
                self.rejected+=1
                return None
        if self.journal:
            self.journal.save(dict(row,online=True))
        self.last[key]=(row,now)
        self.live.add(key)
        self.accepted+=1
        return dict(row,online=True)

    def expire(self,now):
        for key in list(self.live):
            row,t=self.last[key]
            if now-t>self.timeout:
                offline=dict(device=key[0],seat=key[1],generation=row["generation"],
                             sequence=row["sequence"],online=False,owner=None,stopped=None)
                if self.journal:
                    self.journal.save(offline)
                self.live.remove(key)
                yield offline


def attach(node,timeout=2.0,journal=None):
    from std_msgs.msg import String
    book=Observations(timeout,journal)
    publisher=node.create_publisher(String,"teleop/sim/status",128)
    def emit(row):
        publisher.publish(String(data=json.dumps(row,separators=(",",":"))))
    def on_message(message):
        row=book.ingest(message.data,time.monotonic())
        if row is not None:
            emit(row)
    def check():
        for row in book.expire(time.monotonic()):
            emit(row)
    node.create_subscription(String,"teleop/sim/observations",on_message,128)
    node.create_timer(min(.1,timeout/2),check)
    return book


if __name__=="__main__":
    import rclpy
    import argparse
    import sys
    from journal import Journal
    parser=argparse.ArgumentParser()
    parser.add_argument("--database",help="single writer; supply a higher observer generation after restart")
    options,other=parser.parse_known_args()
    rclpy.init(args=[sys.argv[0]]+other)
    storage=Journal(options.database) if options.database else None
    node=rclpy.create_node("teleop_status_monitor")
    try:
        attach(node,journal=storage)
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        if storage: storage.close()
        node.destroy_node()
        rclpy.try_shutdown()
