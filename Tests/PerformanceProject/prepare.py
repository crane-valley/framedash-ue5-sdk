"""Assemble an isolated probe. Only the staged SDK copy is instrumented."""
import argparse
from pathlib import Path
from shutil import copy2, copytree


def prepare(project: Path, sdk: Path, destination: Path, timing: bool = False) -> None:
    if destination.name != "FdProbe" or destination.exists():
        raise ValueError("Use a new, short project directory named FdProbe")
    if destination.is_relative_to(sdk) or destination.is_relative_to(project):
        raise ValueError("Stage outside the source trees")
    destination.mkdir(parents=True)
    copy2(project / "FdProbe.uproject", destination)
    for name in ("Config", "Source"):
        copytree(project / name, destination / name)
    (destination / "Content").mkdir()
    plugin = destination / "Plugins" / "Framedash"
    plugin.mkdir(parents=True)
    copy2(sdk / "Framedash.uplugin", plugin)
    for name in ("Config", "Resources", "Source"):
        copytree(sdk / name, plugin / name)
    instrument(plugin, timing)


def instrument(plugin: Path, timing: bool = False) -> None:
    source = plugin / "Source/Framedash/Private/FramedashSubsystem.cpp"
    text = source.read_text(encoding="utf-8-sig")
    anchor = "\tconst double NowSeconds = FPlatformTime::Seconds();"
    if text.count(anchor) != 1 or "FdProbeObserve" in text:
        raise ValueError("Unexpected SDK Tick implementation")
    hook = """
#if UE_BUILD_TEST && PLATFORM_WINDOWS && !WITH_EDITOR
	extern void FdProbeObserve(const UFramedashSubsystem*, double, uint64);
	FdProbeObserve(this, NowSeconds, GFrameCounter);
#endif"""
    text = text.replace(anchor, anchor + hook)
    if timing:
        call = "\tif (PerformanceRun.IsValid()) TickPerformanceRun(NowSeconds);"
        if text.count(call) != 1:
            raise ValueError("Unexpected capture hook")
        measured = """
#if UE_BUILD_TEST && PLATFORM_WINDOWS && !WITH_EDITOR
	const uint64 BeforeRunTick = FPlatformTime::Cycles64();
#endif
""" + call + """
#if UE_BUILD_TEST && PLATFORM_WINDOWS && !WITH_EDITOR
	const uint64 AfterRunTick = FPlatformTime::Cycles64();
	extern void FdProbeScope(const UFramedashSubsystem*, uint64);
	FdProbeScope(this, AfterRunTick - BeforeRunTick);
#endif"""
        text = text.replace(call, measured)
    source.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--timing", action="store_true", help="Bracket the capture branch with QPC reads")
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    prepare(root, root.parent.parent, args.destination.resolve(), args.timing)
