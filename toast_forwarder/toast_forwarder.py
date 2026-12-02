import argparse
import ctypes
import html
import logging
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET
from pathlib import Path

TARGET_AUMID = "B9ECED6F.ASUSPCAssistant_qmba6cd70vzyy!App"
FORWARDER_AUMID = "AsusBatteryNotiBlock.MyAsusForwarder"
BLOCKED_TAGS = {"akh-bhc-acdc"}
BLOCKED_LAUNCH_SUBSTRINGS = ("acin_bkgnd",)


def get_app_dir() -> Path:
    base = Path(os.environ.get("LOCALAPPDATA", tempfile.gettempdir()))
    d = base / "AsusBatteryNotiBlock"
    d.mkdir(parents=True, exist_ok=True)
    return d


def configure_logging() -> None:
    log_file = get_app_dir() / "toast_forwarder.log"
    handlers: list[logging.Handler] = [
        logging.FileHandler(log_file, encoding="utf-8")
    ]
    if sys.stdout is not None:
        handlers.append(logging.StreamHandler(sys.stdout))
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s | %(levelname)s | %(message)s",
        handlers=handlers,
    )


def acquire_single_instance_mutex() -> ctypes.c_void_p | None:
    kernel32 = ctypes.windll.kernel32
    handle = kernel32.CreateMutexW(None, False, "Local\\AsusToastForwarderMutex")
    if not handle:
        return None
    if kernel32.GetLastError() == 183:  # ERROR_ALREADY_EXISTS
        kernel32.CloseHandle(handle)
        return None
    return handle


def is_battery_notification(tag: str | None, payload: str | None) -> bool:
    if tag and tag.strip().lower() in BLOCKED_TAGS:
        return True

    if not payload:
        return False

    try:
        root = ET.fromstring(payload)
    except ET.ParseError:
        lower = payload.lower()
        return any(s in lower for s in BLOCKED_LAUNCH_SUBSTRINGS)

    launch = (root.attrib.get("launch") or "").lower()
    if any(s in launch for s in BLOCKED_LAUNCH_SUBSTRINGS):
        return True

    texts = [
        (el.text or "").strip().lower()
        for el in root.findall(".//text")
        if (el.text or "").strip()
    ]
    joined = " | ".join(texts)
    if "battery care mode" in joined and "charge is limited to" in joined:
        return True

    return False


def extract_toast_content(payload: str) -> tuple[list[str], str | None]:
    try:
        root = ET.fromstring(payload)
    except ET.ParseError:
        return (["MyASUS Notification", payload[:200]], None)

    texts = [
        (el.text or "").strip()
        for el in root.findall(".//text")
        if (el.text or "").strip()
    ]
    if not texts:
        texts = ["MyASUS Notification"]

    image_src = None
    img = root.find(".//image")
    if img is not None:
        src = img.attrib.get("src")
        if src:
            image_src = src

    return (texts, image_src)


def show_forwarded_toast(
    texts: list[str],
    image_src: str | None = None,
    aumid: str = FORWARDER_AUMID,
) -> bool:
    title = html.escape(texts[0])
    body_lines = "".join(f"<text>{html.escape(t)}</text>" for t in texts[1:4])
    img_xml = ""
    if image_src:
        img_xml = f'<image placement="appLogoOverride" src="{html.escape(image_src)}"/>'

    toast_xml = (
        "<toast>"
        "<visual><binding template=\"ToastGeneric\">"
        f"<text>{title}</text>"
        f"{body_lines}"
        f"{img_xml}"
        "</binding></visual>"
        "</toast>"
    )

    ps_script = (
        "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null; "
        "[Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom.XmlDocument, ContentType = WindowsRuntime] | Out-Null; "
        "$xml = New-Object Windows.Data.Xml.Dom.XmlDocument; "
        "$xml.LoadXml($env:FWD_TOAST_XML); "
        "$toast = [Windows.UI.Notifications.ToastNotification]::new($xml); "
        "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($env:FWD_AUMID).Show($toast)"
    )

    env = os.environ.copy()
    env["FWD_TOAST_XML"] = toast_xml
    env["FWD_AUMID"] = aumid

    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    res = subprocess.run(
        ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", ps_script],
        env=env,
        capture_output=True,
        text=True,
        creationflags=creationflags,
        timeout=10,
    )
    if res.returncode != 0:
        logging.error("Failed to show forwarded toast: %s", res.stderr.strip())
        return False
    return True


def snapshot_query(
    src_dir: Path,
    handler_id: int | None,
    min_id: int,
) -> tuple[int | None, list[dict]]:
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        for name in ("wpndatabase.db", "wpndatabase.db-wal", "wpndatabase.db-shm"):
            s = src_dir / name
            if s.exists():
                shutil.copy2(s, tmp_dir / name)

        conn = sqlite3.connect(tmp_dir / "wpndatabase.db")
        conn.row_factory = sqlite3.Row
        try:
            if handler_id is None:
                row = conn.execute(
                    "SELECT RecordId FROM NotificationHandler WHERE PrimaryId = ?",
                    (TARGET_AUMID,),
                ).fetchone()
                handler_id = int(row["RecordId"]) if row else None

            if handler_id is None:
                return (None, [])

            rows = conn.execute(
                "SELECT * FROM Notification WHERE HandlerId = ? AND Id > ? ORDER BY Id ASC",
                (handler_id, min_id),
            ).fetchall()
            return (handler_id, [dict(r) for r in rows])
        finally:
            conn.close()


def get_initial_high_water_mark(src_dir: Path) -> tuple[int | None, int]:
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        for name in ("wpndatabase.db", "wpndatabase.db-wal", "wpndatabase.db-shm"):
            s = src_dir / name
            if s.exists():
                shutil.copy2(s, tmp_dir / name)

        conn = sqlite3.connect(tmp_dir / "wpndatabase.db")
        conn.row_factory = sqlite3.Row
        try:
            h = conn.execute(
                "SELECT RecordId FROM NotificationHandler WHERE PrimaryId = ?",
                (TARGET_AUMID,),
            ).fetchone()
            handler_id = int(h["RecordId"]) if h else None
            m = conn.execute("SELECT COALESCE(MAX(Id), 0) AS MaxId FROM Notification").fetchone()
            max_id = int(m["MaxId"]) if m else 0
            return (handler_id, max_id)
        finally:
            conn.close()


def wal_signature(wal_path: Path) -> tuple[int, int] | None:
    """Return (mtime_ns, size) for SQLite's Write-Ahead Log (wpndatabase.db-wal).

    Windows's WpnUserService appends incoming toast changes to the -wal sidecar
    file before checkpointing them into wpndatabase.db, so checking its
    timestamp/size lets us skip copying and querying until a real write occurs.
    """
    try:
        st = wal_path.stat()
        return (st.st_mtime_ns, st.st_size)
    except FileNotFoundError:
        return None


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Suppress MyASUS battery toast banners while forwarding other MyASUS toasts."
    )
    parser.add_argument("--dry-run", action="store_true", help="Log actions without popping toasts.")
    parser.add_argument("--test", action="store_true", help="Send a test forwarded toast and exit.")
    parser.add_argument("--interval-ms", type=int, default=50, help="WAL poll interval in ms.")
    parser.add_argument("--aumid", default=FORWARDER_AUMID, help="AUMID used for forwarded toasts.")
    args = parser.parse_args()

    configure_logging()

    if args.test:
        ok = show_forwarded_toast(
            ["MyASUS Forwarder Test", "Non-battery MyASUS notifications will appear like this."],
            aumid=args.aumid,
        )
        return 0 if ok else 1

    mutex = acquire_single_instance_mutex()
    if not mutex:
        logging.info("Another toast_forwarder instance is already running. Exiting.")
        return 0

    src_dir = Path(os.environ["LOCALAPPDATA"]) / "Microsoft" / "Windows" / "Notifications"
    wal_path = src_dir / "wpndatabase.db-wal"

    handler_id, high_water = get_initial_high_water_mark(src_dir)
    logging.info(
        "Started toast_forwarder (handler_id=%s, high_water_id=%d, dry_run=%s)",
        handler_id, high_water, args.dry_run,
    )

    last_sig = wal_signature(wal_path)
    sleep_sec = max(0.02, args.interval_ms / 1000.0)

    while True:
        sig = wal_signature(wal_path)
        if sig != last_sig:
            last_sig = sig
            try:
                handler_id, rows = snapshot_query(src_dir, handler_id, high_water)
                for row in rows:
                    nid = int(row.get("Id", 0))
                    if nid > high_water:
                        high_water = nid

                    tag = row.get("Tag")
                    payload = row.get("Payload")
                    if isinstance(payload, bytes):
                        payload = payload.decode("utf-8", errors="replace")

                    if is_battery_notification(tag, payload):
                        logging.info("SUPPRESSED battery toast Id=%d Tag=%r", nid, tag)
                        continue

                    texts, img_src = extract_toast_content(payload or "")
                    logging.info("FORWARDING non-battery toast Id=%d Tag=%r Title=%r", nid, tag, texts[0])
                    if not args.dry_run:
                        show_forwarded_toast(texts, img_src, aumid=args.aumid)
            except Exception as exc:
                logging.debug("Snapshot read skipped during concurrent WAL write: %s", exc)

        time.sleep(sleep_sec)


if __name__ == "__main__":
    raise SystemExit(main())
