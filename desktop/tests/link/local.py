"""Exercise the synthetic link locally. Never log session descriptions."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys


def run(executable: Path, seconds: int, loss: str = "", fixed: bool = False) -> int:
    children = []
    def start(role: str) -> subprocess.Popen:
        commands = [str(executable), role, "--bind", "127.0.0.1", "--peer", "127.0.0.1",
                    "--seconds", str(seconds)]
        if role == "--send" and loss:
            commands.extend(["--sample-loss", loss])
        if fixed:
            commands.append("--fixed-refresh")
        child = subprocess.Popen(commands, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=None, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        children.append(child)
        return child

    def relay(a: subprocess.Popen, b: subprocess.Popen, expected: str) -> None:
        line = a.stdout.readline(100000)
        if not line:
            raise RuntimeError(f"Missing {expected}. Exit {a.poll()}")
        message = json.loads(line)
        if message.get("type") != expected:
            raise RuntimeError(f"Expected {expected}. Exit {message.get('exit')}")
        if loss == "fragment":
            feedback = (v.strip() for v in message["sdp"].splitlines())
            if not any(v in ("a=rtcp-fb:102 nack", "a=rtcp-fb:* nack") for v in feedback):
                raise RuntimeError("No negotiated generic RTCP NACK")
        b.stdin.write(line)
        b.stdin.flush()

    try:
        viewer = start("--receive")
        host = start("--send")
        relay(viewer, host, "offer")
        relay(host, viewer, "answer")
        failed = False
        for child in (host, viewer):
            child.wait(timeout=seconds + 45)
            result = json.loads(child.stdout.readline(100000))
            if result.get("type") != "result":
                raise RuntimeError("Missing synthetic result")
            print(json.dumps(result, sort_keys=True))
            failed |= child.returncode != 0
            if result["role"] == "sender" and loss:
                failed |= not result["sample_dropped"]
            if result["role"] == "receiver":
                if loss:
                    failed |= result["decode_failures"] != 0
                    if loss == "fragment":
                        failed |= not result["nack_requests"] or not result["completed_after_nack"]
                    else:
                        failed |= not result["lost_units"] or result["idrs"] < 2
                failed |= result["decoded"] < (0.70 if loss == "marker" else 0.95) * seconds * 60
                failed |= result["color_mismatches"] != 0
        return 1 if failed else 0
    finally:
        for child in children:
            if child.poll() is None:
                child.kill()
                child.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("--seconds", type=int, default=5, choices=range(2, 91))
    parser.add_argument("--sample-loss", choices=("fragment", "marker"), default="")
    parser.add_argument("--fixed-refresh", action="store_true")
    options = parser.parse_args()
    sys.exit(run(options.executable.resolve(), options.seconds, options.sample_loss, options.fixed_refresh))

