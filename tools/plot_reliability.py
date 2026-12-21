"""Два графика по проверенным журналам ПР № 3."""
import argparse
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import FuncFormatter, MaxNLocator
from check_reliability import read, summarize
from run_reliability import ROOT, PROFILES

INK, BLUE, TEAL, RED = "#18283e", "#215388", "#10746e", "#aa401b"
plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 12, "text.color": INK,
                     "axes.labelcolor": INK, "xtick.color": INK, "ytick.color": INK})


def fmt(x, n=2):
    return f"{x:.{n}f}".replace(".", ",")


def axes(ylabel, xlabel):
    fig, ax = plt.subplots(figsize=(8.5, 4.65))
    fig.subplots_adjust(left=.095, right=.965, top=.78, bottom=.16)
    for spine in ax.spines.values():
        spine.set_visible(False)
    ax.grid(axis="y", color="#d5dde5", lw=0.85)
    ax.set_axisbelow(True)
    ax.tick_params(length=0, pad=6)
    ax.set_xlabel(xlabel, labelpad=9)
    fig.text(.035, .92, ylabel, fontsize=15, fontweight="bold")
    return fig, ax


def attempts(summary, folder):
    fig, ax = axes("Среднее число попыток на команду", "Заданные потери обменов, %")
    xs = [PROFILES[r["experiment_id"]][0] for r in summary]
    ys = [float(r["avg_attempts"]) for r in summary]
    ax.plot(xs[:4], ys[:4], color=BLUE, lw=2.2, marker="o", ms=8, label="Без задержки")
    for i, marker, color, name in [(4, "s", TEAL, "Задержка 100 мс"), (5, "D", RED, "Джиттер 50–150 мс")]:
        ax.plot(xs[i], ys[i], marker=marker, color=color, ls="", ms=7.5, label=name)
    for i, (x, y) in enumerate(zip(xs, ys)):
        below = i in [1, 2]
        ax.annotate(fmt(y), (x, y), xytext=(0, -21 if below else 10), textcoords="offset points",
                    ha="center", color=BLUE if i < 4 else (TEAL if i == 4 else RED), fontweight="bold")
    ax.set_xlim(-1, 21)
    ax.set_ylim(min(0.975, min(ys)-.03), max(1.05, max(ys)+.045))
    ax.set_xticks([0, 5, 10, 15, 20])
    ax.yaxis.set_major_locator(MaxNLocator(nbins=7, steps=[1, 2, 2.5, 5, 10]))
    ax.yaxis.set_major_formatter(FuncFormatter(lambda x, _: fmt(x)))
    ax.legend(loc="lower left", bbox_to_anchor=(-.07, 1.01), ncol=3, borderaxespad=0,
              frameon=False, handlelength=1.6, columnspacing=1.2, fontsize=11)
    fig.savefig(folder / "attempts_vs_loss.png", dpi=250)
    plt.close(fig)


def timeout(rows, folder):
    fig, ax = axes("Тайм-аут и сглаженное время обмена, мс", "Время от начала серии, с")
    x = [float(r["end_at_ms"])/1000 for r in rows]
    rto = [float(r["rto_ms"]) for r in rows]
    srtt = [float(r["srtt_ms"]) for r in rows]
    repeats = [i for i, r in enumerate(rows) if int(r["attempts"]) > 1]
    ax.plot(x, rto, color=BLUE, lw=2.15, label="RTO после команды")
    ax.plot(x, srtt, color=TEAL, lw=1.9, label="SRTT")
    ax.scatter([x[i] for i in repeats], [rto[i] for i in repeats], s=40,
               color=RED, edgecolor="white", lw=.65, zorder=5, label="Команда с повтором")
    for values, color in [(rto, BLUE), (srtt, TEAL)]:
        ax.annotate(fmt(values[-1], 1), (x[-1], values[-1]), xytext=(7,-4),
                    textcoords="offset points", color=color, fontweight="bold")
    ax.set_ylim(0, max(360, 1.075 * max(rto)))
    ax.set_xlim(0, max(x)*1.13)
    ax.yaxis.set_major_locator(MaxNLocator(nbins=7))
    ax.xaxis.set_major_locator(MaxNLocator(nbins=8))
    ax.xaxis.set_major_formatter(FuncFormatter(lambda x, _: f"{x:g}".replace(".", ",")))
    ax.legend(loc="lower left", bbox_to_anchor=(-.07, 1.01), ncol=3, borderaxespad=0,
              frameon=False, handlelength=1.6, columnspacing=1.35, fontsize=11)
    fig.savefig(folder / "rto_jitter.png", dpi=250)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", type=Path, default=ROOT / "docs")
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    folder = args.output or args.dir / "graphs"
    folder.mkdir(exist_ok=True, parents=True)
    stats = summarize(args.dir, args.count, PROFILES)
    attempts(stats, folder)
    timeout([r for r in read(args.dir / "reliability_samples.csv")
             if r["experiment_id"] == "jitter_loss_10"], folder)
    print(folder)
