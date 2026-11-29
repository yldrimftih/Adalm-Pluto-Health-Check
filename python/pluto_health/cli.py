"""Headless runner: python -m pluto_health.cli [--sim] [--uri URI] [--tests a,b] [--yes]"""
from __future__ import annotations

import argparse
import sys

from . import checks, config, device, sim
from .instruments import SignalGenerator, SpectrumAnalyzer


def main(argv=None):
    ap = argparse.ArgumentParser(description="ADALM-Pluto health check (headless)")
    ap.add_argument("--sim", action="store_true", help="use simulated Plutos and instruments")
    ap.add_argument("--uri", help="device URI (default: first Pluto found)")
    ap.add_argument("--tests", default="all", help="comma separated test ids or 'all'")
    ap.add_argument("--yes", action="store_true", help="do not wait at cabling prompts")
    ap.add_argument("--no-gen", action="store_true")
    ap.add_argument("--no-sa", action="store_true")
    ap.add_argument("--list", action="store_true", help="list devices and tests, then exit")
    args = ap.parse_args(argv)

    bench = config.load_bench()
    limits = config.load_limits()
    world = sim.SimWorld(bench) if args.sim else None
    devs = sim.scan() if args.sim else device.scan()

    if args.list:
        for d in devs:
            print(f"{d['uri']:24s} {d['serial']:20s} {d['description']}")
        for t in checks.TESTS:
            print(f"  {t.id:18s} [{t.setup:6s}] {t.name}")
        return 0

    uri = args.uri or (devs[0]["uri"] if devs else None)
    if not uri:
        print("no Pluto found (use --sim to try the simulator)")
        return 2
    dev = sim.SimPluto(world, uri) if args.sim else device.Pluto(uri)

    gen = sa = None
    if not args.no_gen and bench["signal_generator"].get("enabled"):
        gen = sim.SimGen(world) if args.sim else SignalGenerator(bench["signal_generator"])
        try:
            print("generator:", gen.connect())
        except Exception as e:
            print("generator not available:", e)
            gen = None
    if not args.no_sa and (args.sim or bench["spectrum_analyzer"].get("enabled")):
        sa = sim.SimSA(world) if args.sim else SpectrumAnalyzer(bench["spectrum_analyzer"])
        try:
            print("analyzer:", sa.connect())
        except Exception as e:
            print("analyzer not available:", e)
            sa = None

    def prompt(setup, text):
        print(f"\n### SETUP: {checks.SETUPS[setup]['title']}\n    {text}")
        if world is not None:
            world.setup = setup
        if args.yes:
            return "ok"
        a = input("    [Enter]=continue, s=skip group, a=abort: ").strip().lower()
        return {"s": "skip", "a": "abort"}.get(a, "ok")

    def progress(frac, text):
        print(f"\r   {frac * 100:5.1f}%  {text:40s}", end="", flush=True)

    ids = [t.id for t in checks.TESTS] if args.tests == "all" else args.tests.split(",")
    ctx = checks.TestContext(dev, gen, sa, bench, limits, log=lambda s: print("\n" + s), progress=progress)
    report = checks.Runner(ctx, prompt).run(ids)
    path = checks.save_report(report)
    print(f"\n\nOVERALL: {report['overall'].upper()}   report: {path}")
    for g in (gen, sa):
        if g is not None:
            g.close()
    dev.close()
    return 0 if report["overall"] in ("pass", "warn") else 1


if __name__ == "__main__":
    sys.exit(main())
