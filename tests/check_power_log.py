"""Check release serial records for standby and repeated timed wake cycles."""
from datetime import datetime
import re
import sys

def check(lines):
    logs = [dict(re.findall(r"(\w+)=([^ ]+)", line.strip()))
            for line in lines if "WATCH node=" in line]
    assert len(logs) >= 5
    for row in logs:
        assert row["rtc"] == "OK" and row["target"] == "3300"
        assert all(row[field] == "1" for field in ("mesh", "ble", "backup"))
        assert row["mobile"] == logs[0]["mobile"]
        assert row["bl"] == row["awake"]
        assert row["mhz"] == ("160" if row["awake"] == "1" else "80")
    def interval(a,b):
        return (datetime.fromisoformat(b["time"]) - datetime.fromisoformat(a["time"])).total_seconds()
    off = [i for i in range(len(logs)-1) if logs[i]["awake"] == logs[i+1]["awake"] == "0"
           and interval(logs[i],logs[i+1]) >= 2]
    assert off
    a, b = logs[off[0]], logs[off[0]+1]
    assert (a["ui"],a["reads"]) == (b["ui"],b["reads"])
    assert any(row["awake"] == "1" and int(row["ui"]) > int(b["ui"])
               for row in logs[off[0]+2:])
    # Test procedure records a pre-sleep sample, disconnect and post-boot sample.
    wakes = [(a,b) for a,b in zip(logs,logs[1:]) if b["wake"] == "4" and
             b["awake"] == "1" and 12 <= interval(a,b) <= 25]
    assert len(wakes) >= 3, wakes
    print("Standby counters stable. Timed wakes:", len(wakes))

if __name__ == "__main__":
    with open(sys.argv[1]) as f:
        check(f)
