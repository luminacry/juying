"""Compile and run the actual Android HTTP bridge against a local HTTP server."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "android"))
from build_apk import detect_java, detect_sdk, executable, version_key


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--live", action="store_true", help="also verify all five live Douban collections")
    args = parser.parse_args()
    java_home = detect_java()
    platforms = sorted((detect_sdk() / "platforms").glob("android-*"), key=version_key, reverse=True)
    platform = next(path / "android.jar" for path in platforms if (path / "android.jar").is_file())
    with tempfile.TemporaryDirectory(prefix="juying-net-check-") as directory:
        subprocess.run([str(executable(java_home / "bin", "javac")), "-encoding", "UTF-8",
                        "-classpath", str(platform), "-d", directory,
                        str(ROOT / "android/app/java/dev/aino/bridge/AinoNet.java"),
                        str(ROOT / "tools/AndroidNetCheck.java")], check=True)
        command = [str(executable(java_home / "bin", "java")), "-classpath",
                   directory + os.pathsep + str(platform), "AndroidNetCheck"]
        subprocess.run(command, check=True)
        if args.live:
            subprocess.run(command + ["--live"], check=True)


if __name__ == "__main__":
    main()
