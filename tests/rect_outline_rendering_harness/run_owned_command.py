"""Bounded command receipt for this fixture; no application/profile operations.

Tracks explicit PID descendants with creation ordering. This is sampled process
discovery, not an assertion that every short-lived compiler helper was observed.
Unknown identities and surviving helpers remain visible in the receipt.
"""
import argparse
import ctypes
from ctypes import wintypes
import datetime
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

sys.stdout.reconfigure(encoding="utf-8")
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.OpenProcess.restype = wintypes.HANDLE
k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
k32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
k32.CloseHandle.argtypes = [wintypes.HANDLE]


def birth(handle):
    values = [wintypes.FILETIME() for _ in range(4)]
    if not k32.GetProcessTimes(handle, *[ctypes.byref(v) for v in values]):
        raise ctypes.WinError(ctypes.get_last_error())
    return (values[0].dwHighDateTime << 32) | values[0].dwLowDateTime


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    parser.add_argument("--cwd", required=True)
    parser.add_argument("--timeout", type=float, required=True)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    root = Path(args.out)
    root.mkdir(parents=True, exist_ok=False)
    journal = open(root / "journal.jsonl", "x", encoding="utf-8", buffering=1)

    def event(kind, **fields):
        journal.write(json.dumps({"utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                                  "monotonic": time.monotonic(), "kind": kind, **fields},
                                 ensure_ascii=False) + "\n")
        journal.flush()

    event("admission", argv=command, cwd=str(Path(args.cwd).resolve()), timeout=args.timeout,
          supervisorPid=__import__("os").getpid(),
          supervisorSha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
          executableSha256=hashlib.sha256(Path(command[0]).read_bytes()).hexdigest())
    known = {}
    unknown = []
    rejected = []
    started = time.monotonic()
    with open(root / "stdout.log", "xb") as stdout, open(root / "stderr.log", "xb") as stderr:
        process = subprocess.Popen(command, cwd=args.cwd, stdout=stdout, stderr=stderr)
        event("launched", pid=process.pid)
        handle = k32.OpenProcess(0x1000 | 0x100000, False, process.pid)
        if not handle:
            unknown.append({"pid": process.pid, "reason": "root query handle unavailable"})
        else:
            try:
                created = birth(handle)
                known[process.pid] = {"pid": process.pid, "parentPid": None, "handle": handle,
                                      "creation": created, "role": "command", "exitCode": None}
                event("root_identity", pid=process.pid, creation=created)
            except Exception as error:
                unknown.append({"pid": process.pid, "reason": "root creation unavailable", "error": str(error)})
                if not k32.CloseHandle(handle):
                    unknown.append({"pid": process.pid, "reason": "failed root-query handle close"})
        next_scan = 0.0
        timed_out = False
        while process.poll() is None:
            if time.monotonic() - started > args.timeout:
                timed_out = True
                event("timeout", pid=process.pid)
                # Only the exact subprocess handle is terminated, never a PID
                # sweep or an application/Studio/unknown descendant.
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    unknown.append({"pid": process.pid, "reason": "owned root termination incomplete"})
                break
            if time.monotonic() >= next_scan:
                parents = []
                for pid, item in known.items():
                    code = wintypes.DWORD()
                    if k32.GetExitCodeProcess(item["handle"], ctypes.byref(code)) and code.value == 259:
                        parents.append(pid)
                if parents:
                    query = " or ".join("ParentProcessId=" + str(pid) for pid in parents)
                    script = ("[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false);"
                              "@(Get-CimInstance Win32_Process -Filter '" + query +
                              "' -ErrorAction Stop | Select-Object ProcessId,ParentProcessId,Name,CommandLine)"
                              " | ConvertTo-Json -Compress")
                    try:
                        result = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
                                                capture_output=True, timeout=4, encoding="utf-8")
                        if result.returncode:
                            raise RuntimeError(result.stderr)
                        rows = json.loads(result.stdout) if result.stdout.strip() else []
                        if isinstance(rows, dict):
                            rows = [rows]
                        for row in rows:
                            pid, parent = int(row["ProcessId"]), int(row["ParentProcessId"])
                            if pid in known or parent not in known:
                                continue
                            child = k32.OpenProcess(0x1000 | 0x100000, False, pid)
                            if not child:
                                unknown.append({"pid": pid, "parentPid": parent,
                                                "reason": "discovered child identity unavailable"})
                                continue
                            try:
                                created = birth(child)
                            except Exception as error:
                                unknown.append({"pid": pid, "parentPid": parent,
                                                "reason": "child creation unavailable", "error": str(error)})
                                if not k32.CloseHandle(child):
                                    unknown.append({"pid": pid, "reason": "failed rejected-child handle close"})
                                continue
                            if created < known[parent]["creation"] or created < known[process.pid]["creation"]:
                                rejected.append({"pid": pid, "parentPid": parent, "creation": created,
                                                 "reason": "predates parent/command; PID reuse"})
                                if not k32.CloseHandle(child):
                                    unknown.append({"pid": pid, "reason": "failed stale-child handle close"})
                                continue
                            known[pid] = {"pid": pid, "parentPid": parent, "handle": child,
                                          "creation": created, "name": row["Name"],
                                          "commandLine": row["CommandLine"], "exitCode": None}
                            event("child_admitted", **{k: v for k, v in known[pid].items() if k != "handle"})
                    except Exception as error:
                        unknown.append({"reason": "sampled child discovery failed", "error": str(error)})
                next_scan = time.monotonic() + 0.5
            time.sleep(0.025)
        exit_code = process.poll()
        event("os_root_exit", pid=process.pid, exitCode=exit_code)
    # A short normal drain. Surviving compiler services are reported rather
    # than repeatedly waited on, force-terminated, or mislabeled resources=0.
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        live = False
        for item in known.values():
            code = wintypes.DWORD()
            if not k32.GetExitCodeProcess(item["handle"], ctypes.byref(code)):
                unknown.append({"pid": item["pid"], "reason": "exit query failed"})
            elif code.value == 259:
                live = True
            else:
                item["exitCode"] = code.value
        if not live:
            break
        time.sleep(0.05)
    inventory = []
    for item in known.values():
        record = {k: v for k, v in item.items() if k != "handle"}
        record["state"] = "observed-exited" if item["exitCode"] is not None else "still-active-or-unresolved"
        inventory.append(record)
        if not k32.CloseHandle(item["handle"]):
            unknown.append({"pid": item["pid"], "reason": "query handle close failed"})
    receipt = {"argv": command, "cwd": args.cwd, "timeoutSeconds": args.timeout,
               "supervisorSha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
               "elapsedSeconds": time.monotonic() - started, "rootPid": process.pid,
               "rootExitCode": exit_code, "timedOut": timed_out, "known": inventory,
               "unknown": unknown, "rejectedPidReuse": rejected,
               "discoveryScope": "sampled explicit live parent-PID descendants; short-lived helpers can be missed",
               "ownedKnownResourcesZero": not unknown and all(p["state"] == "observed-exited" for p in inventory)}
    event("end", **receipt)
    journal.close()
    for name in ("stdout.log", "stderr.log", "journal.jsonl"):
        receipt[name + "Sha256"] = hashlib.sha256((root / name).read_bytes()).hexdigest()
    (root / "receipt.json").write_text(json.dumps(receipt, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"rootPid": process.pid, "exitCode": exit_code,
                      "knownResourcesZero": receipt["ownedKnownResourcesZero"],
                      "receipt": str(root / "receipt.json")}, ensure_ascii=False))
    return 124 if timed_out else (exit_code if exit_code is not None else 125)


if __name__ == "__main__":
    raise SystemExit(main())
