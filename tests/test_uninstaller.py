"""Runs the shipped uninstaller (argument 1) on a disposable file system.

The release script also passes the installer payloads (argument 2), so that the
uninstaller is checked against the bundles that are really shipped.
"""
import os
import pathlib
import plistlib
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest

SCRIPT = pathlib.Path(sys.argv.pop(1)).resolve()
PAYLOADS = pathlib.Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else None
VST2_LINK_TARGET = "/Library/Audio/Plug-Ins/VST/CamelCrusher.vst"
MARKER = {"CamelCrusherRebuiltCompatibilityBuild": True}


class Uninstaller(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        base = pathlib.Path(directory.name).resolve()
        self.root, self.home, self.bin = base / "root", base / "home", base / "bin"
        for path in (self.root, self.home, self.bin, base / "download"):
            path.mkdir()
        # Alone in a folder, as a user has it after unzipping the download.
        self.script = base / "download" / SCRIPT.name
        shutil.copy2(SCRIPT, self.script)
        self.sudo_log, self.forgotten = base / "sudo.log", base / "forgotten.log"
        self.sudo_log.touch()
        self.forgotten.touch()
        # Never let a test reach the real sudo, receipts or plug-in registry.
        self.tool("sudo", f'echo "$*" >>"{self.sudo_log}"; exec "$@"')
        self.tool("pluginkit", "exit 0")
        self.tool("pkgutil", f'[ "$1" = --forget ] && echo "$2" >>"{self.forgotten}"; exit 0')
        self.system = self.root / "Library/Audio/Plug-Ins"
        self.user = self.home / "Library/Audio/Plug-Ins"

    def tool(self, name, body):
        path = self.bin / name
        path.write_text(f"#!/bin/bash\n{body}\n")
        path.chmod(0o755)

    def bundle(self, path, identifier, extra=None):
        (path / "Contents").mkdir(parents=True)
        with open(path / "Contents/Info.plist", "wb") as stream:
            plistlib.dump({"CFBundleIdentifier": identifier, **(extra or {})}, stream)
        return path

    def vst3(self, path, class_id="E1DB144BBE744A7CAD98C7380690B8DB"):
        # As built: no identifier in Info.plist, the class ID in moduleinfo.json.
        self.bundle(path, "")
        (path / "Contents/Resources").mkdir()
        (path / "Contents/Resources/moduleinfo.json").write_text(f'{{"CID": "{class_id}",}}')
        return path

    def link(self, path, target=VST2_LINK_TARGET):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(target)
        return path

    def install(self):
        links = [
            self.link(self.system / "VST2/CamelCrusher.vst"),
            self.link(self.user / "VST/CamelCrusher.vst"),
            self.link(self.user / "VST2/CamelCrusher.vst"),
        ]
        if PAYLOADS:
            for part in ("au", "vst2", "vst3"):
                shutil.copytree(PAYLOADS / part, self.root, symlinks=True, dirs_exist_ok=True)
            bundles = [self.root / "Applications/CamelCrusher Host.app",
                       self.system / "VST3/CamelCrusher.vst3",
                       self.system / "VST/CamelCrusher.vst"]
            for path in bundles:
                self.assertTrue(path.is_dir(), path)
            return bundles + links
        return links + [
            self.bundle(self.root / "Applications/CamelCrusher Host.app",
                        "dev.rivet.camelcrusher-recalled.host"),
            self.vst3(self.system / "VST3/CamelCrusher.vst3"),
            self.bundle(self.system / "VST/CamelCrusher.vst",
                        "com.camelaudio.vst.CamelCrusher", MARKER),
        ]

    def run_script(self):
        environment = {"HOME": str(self.home), "PATH": f"{self.bin}:{os.environ['PATH']}",
                       "CAMELCRUSHER_UNINSTALL_ROOT": str(self.root)}
        return subprocess.run(["/bin/bash", str(self.script)], env=environment,
                              capture_output=True, text=True)

    def test_removes_everything_the_installer_added(self):
        installed = self.install()
        other = self.bundle(self.system / "VST3/Other.vst3", "com.example.other")
        result = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        for path in installed:
            self.assertFalse(os.path.lexists(path), path)
        self.assertTrue(other.exists())
        self.assertFalse((self.system / "VST2").exists())
        self.assertFalse((self.user / "VST2").exists())
        self.assertEqual(len(self.forgotten.read_text().split()), 3)
        # Administrator rights for the system folders only.
        log = self.sudo_log.read_text()
        self.assertGreaterEqual(log.count(str(self.root)), 4)
        self.assertNotIn(str(self.home), log)

    def test_keeps_what_is_not_ours(self):
        # The original plug-in has the same VST2 bundle ID, but not our marker.
        kept = [
            self.bundle(self.system / "VST/CamelCrusher.vst", "com.camelaudio.vst.CamelCrusher"),
            self.vst3(self.system / "VST3/CamelCrusher.vst3", "0" * 32),
            self.link(self.user / "VST/CamelCrusher.vst", "/somewhere/else.vst"),
        ]
        result = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        for path in kept:
            self.assertTrue(os.path.lexists(path), path)
        self.assertEqual(result.stdout.count("Skipped"), 3)

    def test_folder_in_home_owned_by_root(self):
        # Installers up to 0.8.3 made ~/Library/Audio/Plug-Ins/VST2 as root.
        self.install()
        folder = self.user / "VST2"
        folder.chmod(0o555)
        self.tool("sudo", f'[ -d "{folder}" ] && chmod 755 "{folder}"; exec "$@"')
        result = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(folder.exists())

    def running_app(self, folder):
        # A stand-in process with the command line of the opened app.
        name = f"{folder}/CamelCrusher Host.app/Contents/MacOS/CamelCrusherHost"
        process = subprocess.Popen([name, "60"], executable="/bin/sleep")
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process

    def test_quits_the_running_app(self):
        self.install()
        running = self.running_app(self.root / "Applications")
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual(running.wait(timeout=5), -signal.SIGTERM)

    def test_quits_the_app_when_its_files_are_already_gone(self):
        running = self.running_app(self.root / "Applications")
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual(running.wait(timeout=5), -signal.SIGTERM)

    def test_leaves_other_running_apps(self):
        self.bundle(self.root / "Applications/CamelCrusher Host.app", "com.example.other")
        others = [self.running_app(self.root / "Applications"),
                  self.running_app(self.root / "Elsewhere")]
        self.assertEqual(self.run_script().returncode, 0)
        for process in others:
            self.assertIsNone(process.poll())

    def test_reports_a_failure(self):
        self.install()
        self.tool("sudo", "exit 1")
        result = self.run_script()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Could not remove", result.stderr)
        self.assertEqual(self.forgotten.read_text(), "")

    def test_nothing_installed(self):
        self.tool("pkgutil", "exit 1")
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual(self.sudo_log.read_text(), "")

    def test_all_names_are_filled_in(self):
        self.assertNotIn("@CAMELCRUSHER", SCRIPT.read_text())


if __name__ == "__main__":
    unittest.main()
