"""ROS 2 Jazzy integration with live RobotSim observations from the Linux test."""
import argparse
import json
import os
import signal
import subprocess
import time
from pathlib import Path
from telemetry_monitor import attach,FIELDS
import rclpy
from rclpy.executors import SingleThreadedExecutor
from std_msgs.msg import String


def require(ok,reason):
    if not ok:
        raise RuntimeError(reason)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--test",type=Path,default=Path("/test"))
    parser.add_argument("--server",type=Path,default=Path("/sigsvr"))
    parser.add_argument("--database",type=Path)
    args=parser.parse_args()
    rclpy.init(args=[])
    executor=SingleThreadedExecutor()
    monitor=rclpy.create_node("teleop_status_monitor")
    probe=rclpy.create_node("teleop_integration_probe")
    executor.add_node(monitor)
    executor.add_node(probe)
    status=[]
    from journal import Journal
    storage=Journal(args.database) if args.database else None
    book=attach(monitor,timeout=1.5,journal=storage)
    pub=probe.create_publisher(String,"teleop/sim/observations",128)
    sub=probe.create_subscription(String,"teleop/sim/status",lambda m:status.append(json.loads(m.data)),128)

    def wait(until,reason,timeout=10):
        deadline=time.monotonic()+timeout
        while not until():
            if time.monotonic()>deadline:
                raise RuntimeError(reason)
            executor.spin_once(timeout_sec=.05)

    try:
        wait(lambda:pub.get_subscription_count()>0 and sub.get_publisher_count()>0,"DDS discovery")
        print("ROS READY",rclpy.get_rmw_implementation_identifier(),flush=True)
        samples=[]
        p=subprocess.Popen([str(args.test.resolve()),str(args.server.resolve()),"--telemetry"],
                           stdout=subprocess.PIPE,text=True,encoding="utf-8",errors="replace",
                           start_new_session=True)
        passed=False
        try:
            for line in p.stdout:
                if not line.startswith("SAMPLE "):
                    print(line.rstrip(),flush=True)
                    passed=passed or line.startswith("EPOLL PASS")
                    continue
                fields=line.split()[1:]
                require(len(fields)==len(FIELDS),"invalid telemetry line")
                row=dict(zip(FIELDS,fields[:2]+list(map(int,fields[2:]))))
                samples.append(row)
                pub.publish(String(data=json.dumps(row)))
                executor.spin_once(timeout_sec=0)
            require(p.wait(timeout=5)==0 and passed and samples,"simulator failed")
        finally:
            if p.poll() is None:
                os.killpg(p.pid,signal.SIGKILL)
                p.wait()
        wait(lambda:sum(m["online"] for m in status)>=len(samples),"missing DDS observations")
        live=[m for m in status if m["online"]]
        require([{k:v for k,v in m.items() if k!="online"} for m in live]==samples,"reordered or missing")
        a=[m for m in samples if m["seat"]=="seatA"]
        require(a[0]["generation"]==1 and a[-1]["generation"]==2,"reconnect not observed")
        require(any(m["stopped"] and m["reason"]==3 for m in samples),"missing timeout")
        print("ROS DELIVERY PASS",len(samples),"statuses",flush=True)
        # Duplicate, old connection and invalid payload must not renew liveness.
        for value in [json.dumps(a[-1]),json.dumps(a[0]),'{}']:
            pub.publish(String(data=value))
        wait(lambda:book.rejected==3,"stale or malformed not rejected")
        wait(lambda:not book.live and any(not x["online"] and x["seat"]=="seatA"
             and x["generation"]==2 and x["owner"] is None for x in status),"offline not published")
        require(book.accepted==len(samples),"unexpected refresh")
        print("ROS STALE PASS rejected=3 offline=1",flush=True)
        # Explicit synthetic new observer session; not proof of actual robot recovery.
        restart=dict(a[-1],generation=3,sequence=1,owner=0)
        pub.publish(String(data=json.dumps(restart)))
        wait(lambda:any(m["online"] and m["generation"]==3 and not m["owner"] for m in status),"recovery")
        if storage:
            require(storage.db.execute("SELECT COUNT(*) FROM observations WHERE online=1").fetchone()[0]==len(samples)+1,"journal mismatch")
            print("JOURNAL PASS accepted",book.accepted,flush=True)
        print("ROS RECOVERY PASS synthetic_observer_epoch=3",flush=True)
    finally:
        if storage:storage.close()
        executor.shutdown()
        probe.destroy_node()
        monitor.destroy_node()
        rclpy.shutdown()


if __name__=="__main__":
    main()
