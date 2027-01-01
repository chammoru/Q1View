"""Regression checks for the subset of Actions path globs used by Q1View."""
import re
from pathlib import Path

import yaml

WORKFLOWS = Path(__file__).resolve().parents[1] / ".github" / "workflows"
EVENTS = ("push", "pull_request")
HEADERS = ("Tests/SharedThemeTestWriter.h", "Tests/WindowsUiPaintTestProbe.h")


def triggers(name):
    # BaseLoader keeps the key "on" as a string.
    return yaml.load((WORKFLOWS / name).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["on"]


def glob(pattern):
    # A single star cannot cross directories; double stars can.
    # Actions also matches zero directories for **/, unlike a literal .*/.
    if "**/" in pattern or not re.fullmatch(r"[A-Za-z0-9_./*-]+", pattern):
        raise ValueError(f"Unsupported filter syntax: {pattern}")
    return re.compile(re.escape(pattern).replace(r"\*\*", ".*").replace(r"\*", "[^/]*"))


def main():
    filters = {}
    for name in ("cmake-core.yml", "viewer-qt.yml"):
        events = triggers(name)
        for event in EVENTS:
            filters[name, event] = events[event]["paths-ignore"]
    reference = next(iter(filters.values()))
    for key, patterns in filters.items():
        if patterns != reference:
            raise ValueError(f"{key}: paths-ignore differs from cmake-core.yml push")

    gallery = triggers("gallery-validation.yml")
    for event in EVENTS:
        for header in HEADERS:
            if header not in gallery[event]["paths"]:
                raise ValueError(f"Gallery {event} missing {header}")

    ignored = [glob(pattern) for pattern in reference]

    def expect(run, *paths):
        # paths-ignore skips a change only if every file is ignored.
        actual = any(not any(g.fullmatch(path) for g in ignored) for path in paths)
        if actual != run:
            raise ValueError(f"{paths}: expected cross-platform run={run}")

    for path in (
        "AGENTS.md", "docs/README.md", "Viewer/MainFrm.cpp", "Comparator/ComparatorDoc.cpp",
        "installer/Q1View.iss", "installer/msix/Assets/StoreLogo.png", *HEADERS,
        "QVisionCore/VideoTimeline.cpp", "QVisionCore/VideoSeekWorker.h", "QVisionCore/QCvUtil.h",
        "Tests/ComparerTypographyIntegrationTests.cpp", "Tests/VideoSeekWorkerTests.vcxproj",
        "Tests/VideoSeekWorkerTests.cpp", "Tests/fixtures/cfr-23976-gop48.mp4",
    ):
        expect(False, path)
    expect(False, "Tests/VideoSeekWorkerTests.cpp", "Tests/fixtures/cfr-23976-gop48.mp4", "AGENTS.md")
    for path in (
        "CMakeLists.txt", "ViewerQt/main.cpp", "tests/core_smoke.cpp", "Tests/QtDrawerTests.cpp",
        "Tests/NewTests.cpp", "Tests/fixtures/sample_16x16.png", "Tests/fixtures/raw/gradient_16x16.yuv420",
        "Tests/fixtures/qt/video.mp4", "QVisionCore/qimage_cs.c", "QCommon/inc/example.h",
        "QCommon/inc/QFileActionsWin.h",
        "SMultithreadPlus/src/SThread.cpp", "QVisionCore/QImageStr.h", "ViewerQt/MainWindow.h",
        "assets/fonts/PretendardVariable.ttf", "packaging/linux/q1view-viewer-qt.desktop",
        "build/Ensure-HeifDependency.ps1", "build/check_ci_paths.py", ".github/workflows/viewer-qt.yml",
        "build/qt-macos-codecs.sh", ".github/actions/qt-macos-codecs/action.yml",
    ):
        expect(True, "Viewer/MainFrm.cpp", path)
    print("Cross-platform path filters and Gallery header triggers verified.")


if __name__ == "__main__":
    main()
