"""横向对比几个公开源清单：接口存活率 + 首集真实可播率。

用法：python tools/probe_lists.py [每组抽样数]
"""
import concurrent.futures as cf
import json
import ssl
import sys
import time
import urllib.parse
import urllib.request

CTX = ssl.create_default_context()
CTX.check_hostname = False
CTX.verify_mode = ssl.CERT_NONE
UA = ("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36")

LISTS = {
    "ziyuanzhan": ("https://raw.githubusercontent.com/mylazily/ziyuanzhan/main/docs/data/online.json", "ziyuanzhan"),
    "libretv-merge": ("https://raw.githubusercontent.com/haojun19980728-prog/libretv-source-list/main/libretv-sources.json", "libretv"),
    "tv-sources": ("https://raw.githubusercontent.com/ljfbin2/tv-sources/main/sources.json", "libretv"),
    "maccms-checker": ("https://raw.githubusercontent.com/WDXwang/maccms-source-checker/main/output/libretv_apis.json", "apis"),
    "tvbox-qist": ("https://raw.githubusercontent.com/qist/tvbox/master/api.json", "apis"),
}


def fetch(url, timeout=12, limit=200000):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout, context=CTX) as r:
        return r.status, r.read(limit)


def parse(kind, text):
    d = json.loads(text.lstrip("\ufeff"))
    out = []
    if kind == "ziyuanzhan":
        for it in d.get("data", []):
            api = (it.get("api") or "").strip()
            if api.startswith("http"):
                out.append((it.get("name") or api, api))
    elif kind == "libretv":
        for it in d.get("sources", []):
            api = (it.get("url") or "").strip()
            if api.startswith("http"):
                out.append((it.get("name") or api, api))
    elif kind == "apis":
        arr = d if isinstance(d, list) else d.get("apis", [])
        for it in arr:
            api = (it.get("api") or it.get("url") or "").strip()
            if api.startswith("http"):
                out.append((it.get("name") or api, api))
    return out


def classify(blob):
    head = blob[:600]
    i = 0
    while i < len(head) and head[i] in b"\xef\xbb\xbf\r\n \t":
        i += 1
    if head[i:i + 7] == b"#EXTM3U":
        return 1
    low = head.lower()
    if b"#extinf" in blob[:4096]:
        return 1
    if head[i:i + 1] == b"<" or b"<head" in low or b"<meta" in low:
        return 2
    if len(blob) > 12 and blob[4:8] == b"ftyp":
        return 1
    if head[:3] == b"FLV":
        return 1
    return 2


def playable(url):
    if not url.lower().startswith("http"):
        return False
    try:
        st, blob = fetch(url, 9, 4096)
        if st >= 400 or not blob:
            return False
        return classify(blob) == 1
    except Exception:
        return False


def probe_one(item):
    name, api = item
    base = api.rstrip("/")
    t0 = time.time()
    try:
        st, blob = fetch(base + "/?ac=detail&pg=1&t=1", 12)
        d = json.loads(blob.decode("utf-8", "replace").lstrip("\ufeff"))
        lst = d.get("list") or []
        if st >= 400 or not lst:
            return (name, api, "列表空", 0, 0, time.time() - t0)
    except Exception as e:
        return (name, api, "接口失败:" + type(e).__name__, 0, 0, time.time() - t0)
    ok = 0
    tot = 0
    for v in lst[:2]:
        pu = v.get("vod_play_url") or ""
        for part in pu.split("#")[:1]:
            if "$" not in part:
                continue
            tot += 1
            if playable(part.split("$", 1)[1]):
                ok += 1
    return (name, api, "ok", ok, tot, time.time() - t0)


def main():
    sample = int(sys.argv[1]) if len(sys.argv) > 1 else 10
    rows = {}
    for tag, (url, kind) in LISTS.items():
        try:
            st, body = fetch(url, 20)
            items = parse(kind, body.decode("utf-8", "replace"))
            print(f"{tag:16} 清单 {len(items)} 条")
            rows[tag] = items
        except Exception as e:
            print(f"{tag:16} 清单拉取失败 {type(e).__name__} {str(e)[:60]}")

    summary = []
    for tag, items in rows.items():
        pick = items[:sample]
        ok_api = ok_play = tot_play = 0
        with cf.ThreadPoolExecutor(10) as ex:
            for name, api, note, o, t, dt in ex.map(probe_one, pick):
                if note == "ok":
                    ok_api += 1
                    ok_play += o
                    tot_play += t
                print(f"  {tag:14} {note:22} {o}/{t} {dt:4.1f}s {name[:18]}")
        summary.append((tag, len(items), ok_api, ok_play, tot_play, len(pick)))

    print("\n=== 汇总 ===")
    print(f"{'清单':16}{'条目':>6}{'接口通':>8}{'首集可播':>10}")
    for tag, n, a, p, t, pick in summary:
        print(f"{tag:16}{n:>6}{a:>4}/{pick:<3}{p:>6}/{t:<4}")


if __name__ == "__main__":
    main()
