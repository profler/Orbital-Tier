"""Графики ПР № 2. Пример: python tools/plot_latency.py --input docs/latency_samples.csv"""

import argparse
import csv
import math
from pathlib import Path
from statistics import mean, median

import matplotlib

matplotlib.use("Agg")  # Воспроизводимая отрисовка без графического окружения.
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.patches import Patch
from matplotlib.ticker import FuncFormatter, MaxNLocator

ROOT = Path(__file__).resolve().parents[1]
SERIES = ("baseline", "delay_50", "delay_100", "jitter", "loss_5", "combined")
INK, BLUE, TEAL, RED = "#18283e", "#215388", "#188880", "#b73922"
SIZE = (9, 5.55)


def read_samples(path):
    """На PING приходится одна основная строка. Диагностические события её не заменяют."""
    data = {key: {} for key in SERIES}
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream, delimiter=";")
        required = {"experiment_id", "sample", "rtt_ms", "srtt_ms", "status"}
        if not required.issubset(rows.fieldnames or []):
            raise ValueError("Проверьте заголовок CSV и разделитель «;»")
        for row in rows:
            key = row["experiment_id"]
            if key not in data or row["status"] not in ("received", "timeout"):
                continue
            try:
                index = int(row["sample"])
                if index < 1 or index in data[key]:
                    raise ValueError("Повторный или недопустимый номер измерения")
                point = None
                if row["status"] == "received":
                    point = (float(row["rtt_ms"]), float(row["srtt_ms"]))
                    if not all(math.isfinite(x) and x >= 0 for x in point):
                        raise ValueError("Некорректное значение RTT или SRTT")
                data[key][index] = point
            except (TypeError, ValueError) as exc:
                raise ValueError(f"{path}, строка {rows.line_num}. {exc}") from exc
    for key, samples in data.items():
        if not samples or max(samples) != len(samples):
            raise ValueError(f"{key} — ожидается непрерывная нумерация измерений от 1")
    return data


def number(value, digits=3):
    return f"{value:.{digits}f}".replace(".", ",")


def axes_style(ax, axis, ticks, integer=False):
    ax.grid(axis=axis, color="#dce3e9", linewidth=0.8)
    ax.set_axisbelow(True)
    ax.tick_params(length=0, pad=5, labelsize=10)
    scale = ax.xaxis if axis == "x" else ax.yaxis
    scale.set_major_locator(MaxNLocator(nbins=ticks, integer=integer, min_n_ticks=2))
    scale.set_major_formatter(FuncFormatter(lambda x, _: f"{x:g}".replace(".", ",")))


def draw_rtt(data):
    fig, panels = plt.subplots(3, 2, figsize=SIZE, sharex=True)
    fig.subplots_adjust(left=.095, right=.97, top=.86, bottom=.125, hspace=.65, wspace=.28)
    fig.text(.025, .945, "RTT по измерениям, мс", fontsize=15, weight="bold")
    fig.legend(handles=[Line2D([], [], color=BLUE, label="RTT"),
                        Line2D([], [], marker="x", linestyle="", color=RED, label="Тайм-аут")],
               loc="upper right", ncol=2, frameon=False, bbox_to_anchor=(.985, 1))
    count = max(map(len, data.values()))
    for ax, (key, samples) in zip(panels.flat, data.items()):
        axes_style(ax, "y", 3)
        ax.set_title(key, loc="left", fontsize=11, weight="bold")
        # NaN разрывает линию. Кресты над ней не задают фиктивное значение RTT.
        x = sorted(samples)
        y = [samples[i][0] if samples[i] else math.nan for i in x]
        ax.plot(x, y, color=BLUE, linewidth=1.1, marker=".", markersize=2.7)
        missing = [i for i in x if samples[i] is None]
        ax.scatter(missing, [.96] * len(missing), transform=ax.get_xaxis_transform(),
                   marker="x", color=RED, clip_on=False, s=28, zorder=4)
        times = [point[0] for point in samples.values() if point]
        low, high = (min(times), max(times)) if times else (0, 1)
        span = max(high - low, .01, high * .001)
        ax.set_ylim(max(0, low - .08 * span), high + .26 * span)
    panels[0, 0].set_xlim(1 - .02 * count, count + .02 * count)
    ticks = {max(1, round(count * i / 5)) for i in range(6)}
    panels[0, 0].set_xticks(sorted(ticks))
    fig.supxlabel("Номер запроса PING", fontsize=11, y=.017)
    return fig


def draw_summary(data):
    fig, (delay, loss) = plt.subplots(1, 2, figsize=SIZE, width_ratios=(2.05, 1))
    fig.subplots_adjust(left=.15, right=.97, bottom=.095, top=.83, wspace=.12)
    for ax, title in [(delay, "Задержка, мс"), (loss, "Доля потерь, %")]:
        axes_style(ax, "x", 4)
        ax.set_title(title, fontsize=14, weight="bold", loc="left", pad=10)
        ax.set_ylim(len(data) - .5, -.5)
    delay.set_yticks(range(len(data)), data.keys())
    loss.set_yticks([])
    fig.legend(handles=[Patch(color=BLUE, label="Среднее RTT"),
                        Patch(color=TEAL, label="Последнее SRTT"),
                        Patch(color=RED, label="Потери")],
               loc="upper center", ncol=3, frameon=False)

    def bar(ax, pos, value, color, label):
        bars = ax.barh(pos, value, height=.32, color=color, zorder=3)
        if ax is loss and value > 70:
            ax.bar_label(bars, labels=[label], label_type="center", color="white", fontsize=10)
        else:
            ax.bar_label(bars, labels=[label], padding=4, fontsize=10, color=color if value else INK,
                         bbox=dict(facecolor="white", edgecolor="none", pad=0))

    for i, samples in enumerate(data.values()):
        # Порядок строк received соответствует порядку обновления SRTT.
        ok = [point for point in samples.values() if point]
        percent = 100 * (len(samples) - len(ok)) / len(samples)
        bar(loss, i, percent, RED, number(percent, 0 if percent.is_integer() else 2))
        if ok:
            avg = mean(point[0] for point in ok)
            last = ok[-1][1]
            bar(delay, i - .19, avg, BLUE, number(avg))
            bar(delay, i + .19, last, TEAL, number(last))
        else:
            delay.text(0, i, "Нет ответов", va="center")
    delay.set_xlim(0, max(1, delay.dataLim.xmax * 1.34) if delay.has_data() else 1)
    loss.set_xlim(0, min(100, max(1, loss.dataLim.xmax * 1.45)))
    return fig


def draw_distribution(data):
    fig, axes = plt.subplots(1, 3, figsize=SIZE)
    fig.subplots_adjust(left=.079, right=.975, top=.76, bottom=.16, wspace=.29)
    fig.text(.025, .94, "Распределение RTT", fontsize=15, weight="bold")
    fig.legend(handles=[Line2D([], [], color=RED, linestyle="--", label="Медиана")],
               loc="upper right", frameon=False)
    for ax, key in zip(axes, ("baseline", "jitter", "combined")):
        values = [point[0] for point in data[key].values() if point]
        axes_style(ax, "y", 5, integer=True)
        ax.set_title(f"{key}   (n = {len(values)})", loc="left", fontsize=11, weight="bold", pad=22)
        if not values:
            ax.text(.5, .5, "Нет ответов", ha="center", transform=ax.transAxes)
            continue
        mid = median(values)
        ax.text(0, 1.027, f"Медиана {number(mid, 4)} мс", transform=ax.transAxes, fontsize=10)
        ax.hist(values, bins=10, color=BLUE, edgecolor="white", linewidth=.7)
        ax.axvline(mid, color=RED, linestyle="--", linewidth=1.8)
        ax.xaxis.set_major_locator(MaxNLocator(nbins=4, min_n_ticks=3))
        ax.xaxis.set_major_formatter(FuncFormatter(lambda x, _: f"{x:g}".replace(".", ",")))
    fig.supylabel("Число ответов", fontsize=11, x=.005)
    fig.supxlabel("RTT, мс", fontsize=11, y=.022)
    return fig


def main():
    parser = argparse.ArgumentParser(description="Графики задержки по журналу ПР № 2")
    parser.add_argument("--input", type=Path, default=ROOT / "docs/latency_samples.csv")
    parser.add_argument("--output", type=Path, default=ROOT / "docs/graphs")
    args = parser.parse_args()
    try:
        data = read_samples(args.input)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    args.output.mkdir(exist_ok=True, parents=True)
    plt.rcParams.update({"axes.spines.top": False, "axes.spines.right": False,
                         "axes.edgecolor": "#a7b3bf", "text.color": INK,
                         "ytick.color": INK, "xtick.color": INK, "font.size": 11})
    for name, draw in [("rtt", draw_rtt), ("summary", draw_summary), ("distribution", draw_distribution)]:
        fig = draw(data)
        fig.savefig(args.output / (name + ".png"), dpi=240)
        plt.close(fig)


if __name__ == "__main__":
    main()
