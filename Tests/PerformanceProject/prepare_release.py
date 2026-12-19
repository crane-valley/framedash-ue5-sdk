"""Prepare a separate Development or Test game from a trusted, hash-checked GitHub SDK archive."""
import argparse
import hashlib
from pathlib import Path
import shutil
import zipfile


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Unexpected probe anchor: {old}")
    return text.replace(old, new)


def variant(template, inject):
    text = replace_once(template, '#include "HAL/PlatformTime.h"',
                        '#include "HAL/PlatformTime.h"\n#include "HAL/PlatformMisc.h"')
    text = replace_once(text, 'if (!bOff && !Sdk->IsInitialized())',
                        'if (Sdk->IsInitialized() || bOff) { Fail(); return; }')
    text = replace_once(text, 'Sdk->InitializeTelemetry(FGuid::NewGuid().ToString(),',
                        'const FString Key = FPlatformMisc::GetEnvironmentVariable(TEXT("FD_PROBE_WRITE_KEY"));\n'
                        '\t\t\t\tif (Key.IsEmpty()) { Fail(); return; }\n'
                        '\t\t\t\tSdk->InitializeTelemetry(Key,')
    text = replace_once(text, 'TEXT("fd-probe-test")', 'TEXT("probe-@REV@")')
    text = replace_once(text, '181ef082-local', 'sha256-@REV@')
    text = replace_once(text, 'feature/ue5-test-environment', 'fixture/release')
    if inject:
        text = replace_once(text, 'if (Index == 350)',
                            'if (Index > 0 && Index < Count && Index % 50 == 0) '
                            '{ FPlatformProcess::SleepNoStats(0.050f); }\n\t\t\tif (Index == 350)')
    revision = hashlib.sha256(text.encode()).hexdigest()
    return text.replace('@REV@', revision)


def prepare(source, dest, archive, digest, candidate):
    source = source.resolve()
    dest = dest.resolve()
    if dest.name != "FdProbe" or dest.is_relative_to(source.parents[1]):
        raise ValueError("Use a separate FdProbe project outside the SDK")
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest.lower():
        raise ValueError("SDK digest mismatch")
    module = Path("Source/FdProbe/FdProbe.cpp")
    template = (source / module).read_text(encoding="utf-8")
    if candidate:
        if (dest / module).read_text(encoding="utf-8") != variant(template, False):
            raise ValueError("Expected an unchanged A fixture")
    else:
        dest.mkdir(parents=True, exist_ok=False)
        (dest / "Content").mkdir()
        for folder in ["Config", "Source"]:
            shutil.copytree(source / folder, dest / folder)
        shutil.copyfile(source / "FdProbe.uproject", dest / "FdProbe.uproject")
    with zipfile.ZipFile(archive) as sdk:
        members = set()
        for entry in sdk.infolist():
            path = Path(entry.filename)
            if path.parts[:1] != ("Framedash",) or ".." in path.parts or ":" in entry.filename:
                raise ValueError("Unexpected archive path")
            if not entry.is_dir():
                if path in members:
                    raise ValueError("Duplicate archive member")
                members.add(path)
                target = dest / "Plugins" / path
                if not target.resolve().is_relative_to(dest / "Plugins"):
                    raise ValueError("Plugin files must stay inside the project")
                if not candidate:
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(sdk.read(entry))
                # Building FdProbeEditor relinks these DLLs before cooking the map.
                if candidate and entry.filename in {
                    "Framedash/Binaries/Win64/UnrealEditor-Framedash.dll",
                    "Framedash/Binaries/Win64/UnrealEditor-FramedashEditor.dll",
                }:
                    continue
                if target.read_bytes() != sdk.read(entry):
                    raise ValueError("Installed SDK has changed")
        if Path("Framedash/Framedash.uplugin") not in members:
            raise ValueError("Missing plugin descriptor")
        code = dest / "Plugins/Framedash/Source"
        if not code.is_dir() or any(p.relative_to(dest / "Plugins") not in members
                                    for p in code.rglob("*") if p.is_file()):
            raise ValueError("Unexpected plugin source tree")
    (dest / module).write_text(variant(template, candidate), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dest", type=Path)
    parser.add_argument("archive", type=Path)
    parser.add_argument("sha256")
    parser.add_argument("--candidate", action="store_true")
    args = parser.parse_args()
    prepare(Path(__file__).resolve().parent, args.dest, args.archive, args.sha256, args.candidate)
