# Makes tools/makers.bin: which maker the first half of a Wi-Fi address belongs to, small enough for the firmware.
# The list is the IEEE's public one, as packed by https://github.com/silverwind/oui-data (npm pack oui-data).
#   python tools/makers.py path/to/oui-data/index.json
# Layout: number of entries (4 bytes), then per entry 3 bytes address and 2 bytes place of the name, then the names with a 0 after each.
import collections
import json
import os
import re
import struct
import sys

# Long company names -> what people call them. The first pattern that fits wins.
KNOWN = [(re.compile(a, re.I), b) for a, b in (
    (r"^apple\b", "Apple"), (r"^samsung", "Samsung"), (r"^espressif", "Espressif"), (r"^tuya", "Tuya"), (r"^amazon", "Amazon"), (r"^google|^nest labs", "Google"),
    (r"^roku", "Roku"), (r"^sonos", "Sonos"), (r"^sony interactive", "Sony PlayStation"), (r"^sony", "Sony"), (r"^nintendo", "Nintendo"), (r"^microsoft", "Microsoft"),
    (r"^intel corp", "Intel"), (r"^lg (electronics|innotek)", "LG"), (r"^huawei", "Huawei"), (r"^xiaomi|^beijing xiaomi", "Xiaomi"), (r"oppo mobile", "Oppo"), (r"^vivo mobile", "Vivo"),
    (r"^oneplus", "OnePlus"), (r"^realme", "Realme"), (r"^honor device", "Honor"), (r"^motorola", "Motorola"), (r"^tp-?link", "TP-Link"), (r"^netgear", "Netgear"), (r"^asustek", "Asus"),
    (r"^hon hai", "Foxconn"), (r"^cloud network technology", "Foxconn"), (r"^murata", "Murata"), (r"^azurewave", "AzureWave"), (r"^liteon|^lite-on", "Lite-On"), (r"^hewlett|^hp inc", "HP"),
    (r"^dell\b", "Dell"), (r"^lenovo", "Lenovo"), (r"^raspberry", "Raspberry Pi"), (r"^philips lighting|^signify", "Philips Hue"), (r"^philips", "Philips"), (r"^ring llc", "Ring"), (r"^wyze", "Wyze"),
    (r"^belkin", "Belkin"), (r"^ubiquiti", "Ubiquiti"), (r"^eero", "Eero"), (r"^cisco", "Cisco"), (r"^commscope|^arris", "Arris"), (r"^vizio", "Vizio"), (r"^tcl|^shenzhen tcl|^huizhou tcl", "TCL"),
    (r"^hisense|^qingdao hisense", "Hisense"), (r"^haier|^qingdao haier", "Haier"), (r"^canon", "Canon"), (r"^seiko epson", "Epson"), (r"^brother", "Brother"), (r"^texas instruments", "Texas Instruments"),
    (r"^realtek", "Realtek"), (r"^bose", "Bose"), (r"^garmin", "Garmin"), (r"^fitbit", "Fitbit"), (r"^irobot", "iRobot"), (r"^roborock|^beijing roborock", "Roborock"), (r"^ecobee", "Ecobee"),
    (r"^lifi labs|^lifx", "LIFX"), (r"^shelly|^allterco", "Shelly"), (r"^wiz\b", "WiZ"), (r"^gaoshengda|^hui ?zhou gaoshengda", "Gaoshengda"), (r"^arcadyan", "Arcadyan"), (r"^sagemcom", "Sagemcom"),
    (r"^technicolor|^vantiva", "Technicolor"), (r"^avm\b", "AVM Fritz"), (r"^zte", "ZTE"), (r"^nokia", "Nokia"), (r"^valve", "Valve"), (r"^gopro", "GoPro"), (r"^tesla", "Tesla"), (r"^peloton", "Peloton"),
    (r"^chamberlain", "Chamberlain MyQ"), (r"^bsh hausger", "Bosch Siemens"), (r"^whirlpool", "Whirlpool"), (r"^ge appliances|^general electric", "GE"), (r"^honeywell|^resideo", "Honeywell"),
    (r"^hangzhou hikvision", "Hikvision"), (r"^zhejiang dahua", "Dahua"), (r"^reolink", "Reolink"), (r"^arlo", "Arlo"), (r"^synology", "Synology"), (r"^qnap", "QNAP"), (r"^western digital", "Western Digital"),
    (r"^universal global scientific", "USI"), (r"^chongqing fugui", "Foxconn"), (r"^pegatron", "Pegatron"), (r"^quanta", "Quanta"), (r"^compal", "Compal"), (r"^giga-?byte", "Gigabyte"), (r"^micro-star", "MSI"),
    (r"^asrock", "ASRock"), (r"^d-link", "D-Link"), (r"^zyxel", "Zyxel"), (r"^aruba", "Aruba"), (r"^ruckus", "Ruckus"), (r"^juniper|^mist systems", "Juniper"), (r"^silicon lab", "Silicon Labs"), (r"^nordic semi", "Nordic"),
    (r"^bouffalo", "Bouffalo Lab"), (r"^beken", "Beken"), (r"^shenzhen bilian", "Bilian"), (r"^fn-?link", "FN-Link"), (r"^ampak", "Ampak"), (r"^china mobile", "China Mobile"), (r"^facebook|^meta platforms|^oculus", "Meta"),
)]
TAIL = re.compile(r"[\s,.]+(inc|incorporated|corp|corporation|corporate|co|company|ltd|limited|llc|l\.l\.c|gmbh|ag|kg|sa|s\.a|s\.a\.s|sas|srl|s\.r\.l|spa|s\.p\.a|bv|b\.v|nv|ab|as|a/s|oy|oyj|plc|pty|pte|pvt|kk|k\.k|"
                  r"gmbh & co|&|int'l|international|technology|technologies|technolgies|electronics|electronic|systems|system|holdings|holding|group|industrial|industry|industries|manufacturing|mfg|"
                  r"communications|communication|communcation|telecommunication|telecommunications|networks|network|digital|equipment|products|co\.,?\s?ltd|\(\w+\))\.?$", re.I)
CITY = re.compile(r"^(shen ?zhen|guang ?dong|guang ?zhou|bei ?jing|shang ?hai|hang ?zhou|dong ?guan|hui ?zhou|zhe ?jiang|jiang ?su|su ?zhou|nan ?jing|cheng ?du|si ?chuan|wu ?han|xia ?men|fu ?jian|qing ?dao|zhu ?hai|tian ?jin|hunan|hong ?kong)\s+(city\s+)?", re.I)

NOBODY = ("private", "ieee registration", "network", "digital", "universal", "alpha", "genius", "integrated device", "servercom private")  # says nothing


def plain(name):
    name = re.sub(r"\s+", " ", name.encode("ascii", "ignore").decode()).strip(" ,.")
    for pattern, short in KNOWN:
        if pattern.search(name):
            return short
    name = re.sub(r"\(.*?\)", " ", name)
    old = None
    while old != name:
        old, name = name, TAIL.sub("", name).strip(" ,.-&")
    city = CITY.sub("", name)
    name = city if len(city) > 3 else name
    words = [w.capitalize() if w.isupper() and len(w) > 4 or w.islower() else w for w in re.sub(r"\s+", " ", name.replace(",", " ")).split(" ")]
    name = " ".join(words)
    while len(name) > 22 and " " in name:
        name = name.rsplit(" ", 1)[0]
    return name[:22].strip(" ,.-&")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    with open(sys.argv[1], encoding="utf-8") as f:
        data = json.load(f)
    makers = {k.upper(): plain(v.split("\n")[0]) for k, v in data.items() if len(k) == 6}
    count = collections.Counter(makers.values())
    known = {b for _, b in KNOWN}
    keep = {k: v for k, v in makers.items() if (count[v] >= 2 or v in known) and len(v) > 1 and v.lower() not in NOBODY}
    pool, place = b"", {}
    for name in sorted(set(keep.values()), key=lambda n: -count[n]):
        place[name] = len(pool)
        pool += name.encode() + b"\0"
    assert len(pool) < 65536, len(pool)
    out = struct.pack("<I", len(keep)) + b"".join(bytes.fromhex(k) + struct.pack("<H", place[keep[k]]) for k in sorted(keep)) + pool
    with open(os.path.join(here, "makers.bin"), "wb") as f:
        f.write(out)
    print(f"{len(makers)} addresses known, {len(keep)} kept, {len(place)} makers, {len(out)} bytes")
    if "-v" in sys.argv:
        print(", ".join(f"{n} {count[n]}" for n in sorted(place, key=lambda n: -count[n])[:260]))


main()
