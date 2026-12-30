# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5"]
# ///
"""Saves what the Room app of a T-Embed measures as a table (CSV) for a spreadsheet, over USB.

  uv run tools/room_log.py                       the last 24 hours, one row every 2 minutes, to room.csv
  uv run tools/room_log.py --hours 168           seven days, one row every 15 minutes
  uv run tools/room_log.py --live 5              a new row every 5 seconds until Ctrl+C, added to the file
  uv run tools/room_log.py -p PORT -o FILE       another port, another file

Always in C, %, hPa, ppm, lux and dB. A field is empty where nobody measured. The times are this computer's."""
import argparse, csv, datetime, json, pathlib, sys, time

HISTORY = {"temp": "tempC", "humidity": "humidity", "pressure": "hPa", "co2": "co2", "light": "lux", "inside": "caseC", "loud": "loudDb"}
LIVE = ["tempC", "humidity", "hPa", "seaHpa", "co2", "lux", "caseC", "dewC", "climbedM", "loudDb"]


def stamp(t):
    return datetime.datetime.fromtimestamp(t).isoformat(sep=" ", timespec="seconds")


def history(t, hours, now=None):
    """The table as a list of rows, the first one with the names."""
    now, columns, every = now or time.time(), {}, 0
    for what, name in HISTORY.items():
        r = t.send(f"room history {what} {hours}", 20)
        if what == "loud" and isinstance(r, dict) and "error" in r:
            continue    # a version from before that
        if not isinstance(r, dict) or "values" not in r:
            raise RuntimeError(f"no history of {what}: {r}")
        every = r["everyMinutes"] * 60
        if any(v is not None for v in r["values"]):
            columns[name] = r["values"]
    rows = [["time", *columns]]
    n = max(map(len, columns.values()), default=0)
    for i in range(n):
        row = [c[i] for c in columns.values()]
        if any(v is not None for v in row):     # it was asleep: no row
            rows.append([stamp(now - (n - 1 - i) * every), *("" if v is None else v for v in row)])
    return rows


def live(t, every, write, stop=lambda: False, names=LIVE):
    if not isinstance(r := t.send(f"room stream {every}"), dict) or not r.get("ok"):
        raise RuntimeError(f"it does not send: {r}")
    try:
        while not stop():
            line = t.line(1)
            if not line or not line.startswith("!"):
                t.send("ping") if line is None else None    # it only sends while somebody listens
                lines, t.events = t.events, []
            else:
                lines = [line]
            for l in lines:
                try:
                    e = json.loads(l[1:])
                except ValueError:
                    continue
                if e.get("event") == "room" and "warning" not in e:
                    write([stamp(time.time()), *(e.get(k, "") for k in names)])
    finally:
        t.send("room stream off")


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--hours", type=int, default=24, choices=range(1, 169), metavar="1-168")
    a.add_argument("--live", type=int, metavar="SECONDS")
    a.add_argument("-o", "--out", type=pathlib.Path, default=pathlib.Path("room.csv"))
    a.add_argument("-p", "--port")
    a = a.parse_args()
    sys.path.insert(0, str(pathlib.Path(__file__).parent))
    from tk import TKit
    t = TKit(a.port)
    if not a.live:
        rows = history(t, a.hours)
        with open(a.out, "w", newline="", encoding="utf-8") as f:
            csv.writer(f).writerows(rows)
        print(f"{len(rows) - 1} rows in {a.out}")
        return
    new = not a.out.exists() or not a.out.stat().st_size
    names = LIVE
    if not new:     # an older table goes on with the columns it has
        with open(a.out, newline="", encoding="utf-8") as f:
            head = next(csv.reader(f), [])
        names = head[1:] if head[:1] == ["time"] else LIVE
    with open(a.out, "a", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        if new:
            w.writerow(["time", *LIVE])

        def write(row):
            w.writerow(row)
            f.flush()
            print(*row, sep="  ", flush=True)
        try:
            live(t, a.live, write, names=names)
        except KeyboardInterrupt:
            print("Stopped. Saved in", a.out)


if __name__ == "__main__":
    main()
