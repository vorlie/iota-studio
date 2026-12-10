#!/usr/bin/env python3
"""
Iota Studio — Android Dev & Testing Launcher (PyQt6)

One-click helper for managing AVD emulators, building the dual-ABI APK,
deploying to specific adb devices (phone or emulator), pushing .iota/audio
files, simulating screen sizes, and streaming IotaAndroid logcat.
"""

import os
import re
import subprocess
import sys
from datetime import datetime
from pathlib import Path

from PyQt6.QtCore import QProcess, QProcessEnvironment, Qt, QTimer
from PyQt6.QtGui import QFont, QTextCursor
from PyQt6.QtWidgets import (
    QApplication,
    QComboBox,
    QFileDialog,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

ANDROID_DIR = Path(__file__).resolve().parent
APK_PATH = ANDROID_DIR / "app" / "build" / "outputs" / "apk" / "debug" / "app-debug.apk"
APP_ID = "dev.vorlie.iotastudio"
MAIN_ACTIVITY = f"{APP_ID}/.MainActivity"

SDK_ROOT = Path(os.environ.get("ANDROID_HOME") or (Path.home() / "Android" / "Sdk"))
EMULATOR_BIN = SDK_ROOT / "emulator" / "emulator"
ANDROID_CLI = Path("/opt/android-sdk/cmdline-tools/latest/bin/android")

DARK_QSS = """
QMainWindow, QWidget {
    background-color: #0B0D12;
    color: #F1F5F9;
    font-size: 13px;
}
QGroupBox {
    background-color: #121622;
    border: 1px solid #283146;
    border-radius: 10px;
    margin-top: 10px;
    padding: 12px 10px 10px 10px;
    font-weight: 600;
    color: #94A3B8;
}
QGroupBox::title {
    subcontrol-origin: margin;
    left: 12px;
    padding: 0 6px;
}
QPushButton {
    background-color: #1A2030;
    color: #F1F5F9;
    border: 1px solid #2C364D;
    border-radius: 7px;
    padding: 7px 12px;
    font-weight: 500;
}
QPushButton:hover {
    background-color: #232B40;
    border-color: #38D4FF;
}
QPushButton:pressed {
    background-color: #141926;
}
QPushButton:disabled {
    color: #556075;
    border-color: #1F2636;
}
QPushButton#primaryBtn {
    background-color: #123647;
    color: #38D4FF;
    border: 1px solid #38D4FF;
    font-weight: 600;
}
QPushButton#primaryBtn:hover {
    background-color: #194A61;
}
QPushButton#dangerBtn {
    background-color: #2B171E;
    color: #FF6B6B;
    border: 1px solid #6B2A38;
}
QPushButton#dangerBtn:hover {
    background-color: #3D1E28;
    border-color: #FF6B6B;
}
QComboBox {
    background-color: #171C2A;
    color: #F1F5F9;
    border: 1px solid #2C364D;
    border-radius: 7px;
    padding: 6px 10px;
    min-height: 20px;
}
QComboBox::drop-down {
    border: none;
}
QPlainTextEdit {
    background-color: #080A0F;
    color: #CBD5E1;
    border: 1px solid #242C40;
    border-radius: 8px;
    padding: 6px;
}
"""


class AndroidDevWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("Iota Studio — Android Dev Tool")
        self.resize(860, 680)

        self.cmd_proc: QProcess | None = None
        self.logcat_proc: QProcess | None = None
        self.pending_after_build = False

        self._build_ui()
        self.refresh_devices()
        self.refresh_avds()

    def _build_ui(self):
        root = QWidget()
        self.setCentralWidget(root)
        main_layout = QVBoxLayout(root)
        main_layout.setContentsMargins(14, 12, 14, 12)
        main_layout.setSpacing(10)

        # Header
        header = QHBoxLayout()
        title = QLabel("IOTA STUDIO · ANDROID DEV TOOL")
        title.setStyleSheet("font-size: 14px; font-weight: 700; color: #38D4FF; letter-spacing: 1px;")
        self.status_label = QLabel("Idle")
        self.status_label.setStyleSheet("color: #94A3B8; font-family: monospace;")
        header.addWidget(title)
        header.addStretch()
        header.addWidget(self.status_label)
        main_layout.addLayout(header)

        # Row 1: Target Device + Emulator controls
        top_row = QHBoxLayout()
        top_row.setSpacing(10)

        # Target device box
        dev_box = QGroupBox("Target ADB Device")
        dev_layout = QHBoxLayout(dev_box)
        self.device_combo = QComboBox()
        self.device_combo.setMinimumWidth(260)
        btn_refresh_dev = QPushButton("Refresh")
        btn_refresh_dev.clicked.connect(self.refresh_devices)
        dev_layout.addWidget(self.device_combo, 1)
        dev_layout.addWidget(btn_refresh_dev)
        top_row.addWidget(dev_box, 1)

        # Emulator box
        emu_box = QGroupBox("Emulator (AVD)")
        emu_layout = QHBoxLayout(emu_box)
        self.avd_combo = QComboBox()
        self.avd_combo.setMinimumWidth(140)
        btn_emu_gpu = QPushButton("Start (Window + GPU)")
        btn_emu_gpu.clicked.connect(self.start_emulator_window)
        btn_emu_headless = QPushButton("Start (Headless)")
        btn_emu_headless.clicked.connect(self.start_emulator_headless)
        btn_emu_stop = QPushButton("Stop")
        btn_emu_stop.setObjectName("dangerBtn")
        btn_emu_stop.clicked.connect(self.stop_emulator)
        emu_layout.addWidget(self.avd_combo, 1)
        emu_layout.addWidget(btn_emu_gpu)
        emu_layout.addWidget(btn_emu_headless)
        emu_layout.addWidget(btn_emu_stop)
        top_row.addWidget(emu_box, 1)

        main_layout.addLayout(top_row)

        # Row 2: Build & Deploy + Push & Screen Testing
        mid_row = QHBoxLayout()
        mid_row.setSpacing(10)

        # Build & Deploy
        build_box = QGroupBox("Build & Deploy")
        build_grid = QGridLayout(build_box)
        self.btn_build_deploy = QPushButton("Build + Install + Launch")
        self.btn_build_deploy.setObjectName("primaryBtn")
        self.btn_build_deploy.clicked.connect(self.build_and_deploy)

        self.btn_build = QPushButton("Build Debug APK")
        self.btn_build.clicked.connect(self.build_apk)

        self.btn_install = QPushButton("Install & Launch")
        self.btn_install.clicked.connect(self.install_and_launch)

        self.btn_stop_app = QPushButton("Force Stop App")
        self.btn_stop_app.clicked.connect(self.force_stop_app)

        build_grid.addWidget(self.btn_build_deploy, 0, 0, 1, 2)
        build_grid.addWidget(self.btn_build, 1, 0)
        build_grid.addWidget(self.btn_install, 1, 1)
        build_grid.addWidget(self.btn_stop_app, 2, 0, 1, 2)
        mid_row.addWidget(build_box, 1)

        # Files & Screen Presets
        test_box = QGroupBox("Files, Screenshot & Screen Size")
        test_grid = QGridLayout(test_box)

        btn_push_iota = QPushButton("Push .iota → Download")
        btn_push_iota.clicked.connect(self.push_iota_file)

        btn_push_audio = QPushButton("Push Audio → Music")
        btn_push_audio.clicked.connect(self.push_audio_file)

        btn_screenshot = QPushButton("Capture Screenshot")
        btn_screenshot.clicked.connect(self.capture_screenshot)

        btn_wm_reset = QPushButton("Screen: Native Reset")
        btn_wm_reset.clicked.connect(lambda: self.apply_wm_override(None, None))

        btn_wm_360 = QPushButton("Screen: 360×640dp")
        btn_wm_360.clicked.connect(lambda: self.apply_wm_override("720x1280", "320"))

        btn_wm_320 = QPushButton("Screen: 320×533dp")
        btn_wm_320.clicked.connect(lambda: self.apply_wm_override("480x800", "240"))

        test_grid.addWidget(btn_push_iota, 0, 0)
        test_grid.addWidget(btn_push_audio, 0, 1)
        test_grid.addWidget(btn_screenshot, 1, 0)
        test_grid.addWidget(btn_wm_reset, 1, 1)
        test_grid.addWidget(btn_wm_360, 2, 0)
        test_grid.addWidget(btn_wm_320, 2, 1)
        mid_row.addWidget(test_box, 1)

        main_layout.addLayout(mid_row)

        # Log Console
        log_box = QGroupBox("Output & Logcat")
        log_layout = QVBoxLayout(log_box)
        log_controls = QHBoxLayout()
        self.btn_logcat = QPushButton("Start Logcat (IotaAndroid)")
        self.btn_logcat.clicked.connect(self.toggle_logcat)
        btn_clear = QPushButton("Clear Log")
        btn_clear.clicked.connect(lambda: self.log_view.clear())
        log_controls.addWidget(self.btn_logcat)
        log_controls.addWidget(btn_clear)
        log_controls.addStretch()
        log_layout.addLayout(log_controls)

        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        mono = QFont("Monospace", 10)
        mono.setStyleHint(QFont.StyleHint.Monospace)
        self.log_view.setFont(mono)
        self.log_view.setMaximumBlockCount(3000)
        log_layout.addWidget(self.log_view, 1)

        main_layout.addWidget(log_box, 1)

    def log(self, text: str):
        self.log_view.appendPlainText(text.rstrip("\n"))
        self.log_view.moveCursor(QTextCursor.MoveOperation.End)

    def _base_env(self) -> QProcessEnvironment:
        env = QProcessEnvironment.systemEnvironment()
        env.insert("ANDROID_HOME", str(SDK_ROOT))
        env.insert("ANDROID_SDK_ROOT", str(SDK_ROOT))
        return env

    def selected_serial(self) -> str | None:
        data = self.device_combo.currentData()
        return str(data) if data else None

    def selected_avd(self) -> str | None:
        text = self.avd_combo.currentText().strip()
        return text if text and not text.startswith("(") else None

    def refresh_devices(self):
        prev = self.selected_serial()
        self.device_combo.clear()
        try:
            out = subprocess.check_output(["adb", "devices", "-l"], text=True, stderr=subprocess.STDOUT)
        except Exception as e:
            self.log(f"[error] adb devices failed: {e}")
            return

        for line in out.splitlines()[1:]:
            line = line.strip()
            if not line or "device " not in line:
                continue
            parts = line.split()
            serial = parts[0]
            model_m = re.search(r"model:(\S+)", line)
            model = model_m.group(1) if model_m else serial
            kind = "Emulator" if serial.startswith("emulator-") else ("Wi-Fi" if "_tcp" in serial else "USB")
            label = f"{model} [{kind}] — {serial}"
            self.device_combo.addItem(label, serial)

        if self.device_combo.count() == 0:
            self.device_combo.addItem("(no online adb devices)", None)
        elif prev:
            idx = self.device_combo.findData(prev)
            if idx >= 0:
                self.device_combo.setCurrentIndex(idx)

    def refresh_avds(self):
        self.avd_combo.clear()
        avds = []
        avd_dir = Path.home() / ".android" / "avd"
        if avd_dir.exists():
            for ini in sorted(avd_dir.glob("*.ini")):
                avds.append(ini.stem)
        if not avds:
            avds = ["medium_tablet"]
        for avd in avds:
            self.avd_combo.addItem(avd)

    def _run_command(self, program: str, args: list[str], cwd: Path | None = None, status: str = "Running..."):
        if self.cmd_proc and self.cmd_proc.state() != QProcess.ProcessState.NotRunning:
            QMessageBox.warning(self, "Busy", "Another command is already running.")
            return False

        self.cmd_proc = QProcess(self)
        self.cmd_proc.setProcessEnvironment(self._base_env())
        self.cmd_proc.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        if cwd:
            self.cmd_proc.setWorkingDirectory(str(cwd))

        self.cmd_proc.readyReadStandardOutput.connect(self._on_cmd_output)
        self.cmd_proc.finished.connect(self._on_cmd_finished)

        self.status_label.setText(status)
        self.log(f"\n$ {program} {' '.join(args)}")
        self.cmd_proc.start(program, args)
        return True

    def _on_cmd_output(self):
        if not self.cmd_proc:
            return
        data = bytes(self.cmd_proc.readAllStandardOutput()).decode("utf-8", errors="replace")
        if data:
            self.log(data)

    def _on_cmd_finished(self, exit_code: int, _exit_status):
        self.log(f"[exit {exit_code}]")
        self.status_label.setText("Idle" if exit_code == 0 else f"Failed ({exit_code})")
        if exit_code == 0 and self.pending_after_build:
            self.pending_after_build = False
            self.install_and_launch()
        else:
            self.pending_after_build = False
            QTimer.singleShot(800, self.refresh_devices)

    def start_emulator_window(self):
        avd = self.selected_avd()
        if not avd:
            return
        if not EMULATOR_BIN.exists():
            QMessageBox.critical(self, "Missing Emulator", f"Not found:\n{EMULATOR_BIN}")
            return
        env = os.environ.copy()
        env["ANDROID_HOME"] = str(SDK_ROOT)
        env["ANDROID_SDK_ROOT"] = str(SDK_ROOT)
        subprocess.Popen([str(EMULATOR_BIN), "-avd", avd, "-gpu", "host"], env=env)
        self.log(f"[emulator] Launched '{avd}' with host GPU window.")
        QTimer.singleShot(4000, self.refresh_devices)

    def start_emulator_headless(self):
        avd = self.selected_avd()
        if not avd:
            return
        self._run_command(
            str(ANDROID_CLI),
            ["emulator", "start", "--headless", avd],
            status=f"Booting {avd} (headless)...",
        )

    def stop_emulator(self):
        avd = self.selected_avd()
        if not avd:
            return
        self._run_command(
            str(ANDROID_CLI),
            ["emulator", "stop", avd],
            status=f"Stopping {avd}...",
        )

    def build_apk(self):
        self.pending_after_build = False
        self._run_command(
            str(ANDROID_DIR / "gradlew"),
            ["assembleDebug", "--no-daemon", "--max-workers=2", "--console=plain"],
            cwd=ANDROID_DIR,
            status="Building Debug APK...",
        )

    def build_and_deploy(self):
        if not self.selected_serial():
            QMessageBox.warning(self, "No Device", "Select an online ADB device first.")
            return
        self.pending_after_build = True
        self._run_command(
            str(ANDROID_DIR / "gradlew"),
            ["assembleDebug", "--no-daemon", "--max-workers=2", "--console=plain"],
            cwd=ANDROID_DIR,
            status="Building APK for deploy...",
        )

    def install_and_launch(self):
        serial = self.selected_serial()
        if not serial:
            QMessageBox.warning(self, "No Device", "No online ADB device selected.")
            return
        if not APK_PATH.exists():
            QMessageBox.warning(self, "APK Missing", f"Build the APK first:\n{APK_PATH}")
            return
        cmd = (
            f'adb -s "{serial}" install -r "{APK_PATH}" && '
            f'adb -s "{serial}" shell am force-stop {APP_ID} && '
            f'adb -s "{serial}" shell am start -W -n {MAIN_ACTIVITY}'
        )
        self._run_command("bash", ["-lc", cmd], status=f"Deploying to {serial}...")

    def force_stop_app(self):
        serial = self.selected_serial()
        if not serial:
            return
        self._run_command("adb", ["-s", serial, "shell", "am", "force-stop", APP_ID], status="Stopping app...")

    def push_iota_file(self):
        serial = self.selected_serial()
        if not serial:
            return
        path, _ = QFileDialog.getOpenFileName(
            self, "Select .iota / .viz Project", str(Path.home()), "Iota Projects (*.iota *.viz *.json);;All Files (*)"
        )
        if path:
            self._run_command("adb", ["-s", serial, "push", path, "/sdcard/Download/"], status="Pushing project...")

    def push_audio_file(self):
        serial = self.selected_serial()
        if not serial:
            return
        path, _ = QFileDialog.getOpenFileName(
            self, "Select Audio Track", str(Path.home()), "Audio (*.mp3 *.flac *.wav *.m4a *.ogg *.opus);;All Files (*)"
        )
        if path:
            self._run_command("adb", ["-s", serial, "push", path, "/sdcard/Music/"], status="Pushing audio...")

    def capture_screenshot(self):
        serial = self.selected_serial()
        if not serial:
            return
        ts = datetime.now().strftime("%Y%m%d_%H%M%S")
        out_path = ANDROID_DIR / f"screenshot_{ts}.png"
        cmd = f'adb -s "{serial}" exec-out screencap -p > "{out_path}" && echo "Saved: {out_path}"'
        self._run_command("bash", ["-lc", cmd], status="Capturing screenshot...")

    def apply_wm_override(self, size: str | None, density: str | None):
        serial = self.selected_serial()
        if not serial:
            return
        if size is None:
            cmd = f'adb -s "{serial}" shell wm size reset && adb -s "{serial}" shell wm density reset'
        else:
            cmd = f'adb -s "{serial}" shell wm size {size} && adb -s "{serial}" shell wm density {density}'
        self._run_command("bash", ["-lc", cmd], status="Updating screen metrics...")

    def toggle_logcat(self):
        if self.logcat_proc and self.logcat_proc.state() != QProcess.ProcessState.NotRunning:
            self.logcat_proc.terminate()
            self.logcat_proc = None
            self.btn_logcat.setText("Start Logcat (IotaAndroid)")
            self.log("[logcat stopped]")
            return

        serial = self.selected_serial()
        if not serial:
            QMessageBox.warning(self, "No Device", "Select an online ADB device first.")
            return

        self.logcat_proc = QProcess(self)
        self.logcat_proc.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        self.logcat_proc.readyReadStandardOutput.connect(self._on_logcat_output)
        self.logcat_proc.start("adb", ["-s", serial, "logcat", "-s", "IotaAndroid:V", "AndroidRuntime:E", "DEBUG:F"])
        self.btn_logcat.setText("Stop Logcat")
        self.log(f"[logcat attached to {serial}]")

    def _on_logcat_output(self):
        if not self.logcat_proc:
            return
        data = bytes(self.logcat_proc.readAllStandardOutput()).decode("utf-8", errors="replace")
        if data:
            self.log(data)

    def closeEvent(self, event):
        if self.logcat_proc and self.logcat_proc.state() != QProcess.ProcessState.NotRunning:
            self.logcat_proc.terminate()
        super().closeEvent(event)


def main():
    app = QApplication(sys.argv)
    app.setStyleSheet(DARK_QSS)
    win = AndroidDevWindow()
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
