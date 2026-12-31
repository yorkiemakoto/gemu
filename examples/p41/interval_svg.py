"""Render the seven Q6_K medians from interval.py --report CSV to static SVG."""
import csv
from pathlib import Path
from statistics import median
import sys


def measurements(path):
    groups = {us: [] for us in (0, 100, 250, 400, 600, 750, 1000)}
    with path.open(newline="") as f:
        for row in csv.DictReader(f):
            if row["id"] != "q6k_gemv_17x512" or row["warmup"] == "1":
                continue
            call, period, gap, hz = map(int, (row["cl_ticks"], row["period_ticks"],
                                              row["gap_ticks"], row["hz"]))
            if hz != 54000000 or period != gap + call:
                raise ValueError("invalid timer or return interval")
            groups[int(row["target_us"])].append((call, period))
    for us, samples in groups.items():
        if len(samples) != 63:
            raise ValueError(f"expected 63 samples at {us} us")
        yield us, *(median(col) / 54 for col in zip(*samples))


def chart(data):
    def x(us):
        return 90 + .73 * us

    def y(us):
        return 398 - .15 * us

    yield """<svg xmlns="http://www.w3.org/2000/svg" width="900" height="480" viewBox="0 0 900 480" role="img" aria-labelledby="title desc">
<title id="title">Q6_K 17×512 · Median time by added wait</title>
<desc id="desc">Circles show time inside the CL call. Squares show time between consecutive returns. Each point is a median of 63 measurements. The horizontal axis is added wait in microseconds.</desc>
<rect x="1" y="1" width="898" height="478" rx="14" fill="#0b1829" stroke="#40546c"/>
<g font-family="system-ui, sans-serif" font-size="16" fill="#c4d7e9">
<text x="30" y="40" font-size="22" font-weight="700" fill="#f5f9fc">Q6_K 17×512</text>
<text x="200" y="40">n = 63</text>
<circle cx="365" cy="34" r="5" fill="#52ecd3"/>
<text x="381" y="40">CL call · 同步调用</text>
<rect x="589" y="29" width="10" height="10" fill="#ffbf69"/>
<text x="610" y="40">Return interval · 返回间隔</text>
<text x="30" y="75">Median · 中位数 (µs)</text>
<g text-anchor="middle">
<text x="455" y="461">Added wait · 额外等待 (µs)</text>"""
    for tick in range(0, 2001, 500):
        yield f'<path d="M90 {y(tick)}H820" stroke="#35495e"/>'
        yield f'<text x="72" y="{y(tick)+5}" text-anchor="end">{tick}</text>'
    labels = (0, 750, 1000)
    for us, _, _ in data:
        weight = 700 if us in labels else 400
        yield f'<path d="M{x(us)} 398v6" stroke="#8faac1"/>'
        yield f'<text x="{x(us)}" y="425" font-weight="{weight}">{us}</text>'
    for n, color in [(1, "#52ecd3"), (2, "#ffbf69")]:
        points = [(x(r[0]), y(r[n])) for r in data]
        for group, dash in [(points[:-1], ""), (points[-2:], ' stroke-dasharray="6 6"')]:
            coords = " ".join(f"{a:.1f},{b:.2f}" for a, b in group)
            yield f'<polyline points="{coords}" fill="none" stroke="{color}" stroke-width="3"{dash}/>'
        yield f'<g fill="{color}" font-weight="650">'
        for (a, b), row in zip(points, data):
            if n == 1:
                yield f'<circle cx="{a:.1f}" cy="{b:.2f}" r="4.5"/>'
            else:
                yield f'<rect x="{a-4.5:.1f}" y="{b-4.5:.2f}" width="9" height="9"/>'
            if row[0] in labels:
                # Keep the endpoint labels clear of the final dashed segment.
                offsets = {(1, 750): (52, 5), (1, 1000): (14, 31), (2, 750): (-19, -14)}
                dx, dy = offsets.get((n, row[0]), (0, 27 if n == 1 else -14))
                yield f'<text x="{a+dx:.1f}" y="{b+dy:.2f}">{row[n]:.2f}</text>'
        yield '</g>'
    yield '</g></g></svg>'


if __name__ == "__main__":
    print("\n".join(chart(list(measurements(Path(sys.argv[1]))))))
