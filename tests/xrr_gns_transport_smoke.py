import argparse
import socket
import subprocess
import tempfile
from pathlib import Path


def run(server_command, client_command, port, server_mode, client_mode):
    with tempfile.TemporaryFile(mode="w+t") as diagnostics, subprocess.Popen(
        [*server_command, server_mode, str(port)],
        stdout=subprocess.PIPE,
        stderr=diagnostics,
        text=True,
    ) as server:
        try:
            ready = server.stdout.readline()
            if ready.strip() != "Listening":
                output, _ = server.communicate(timeout=10)
                diagnostics.seek(0)
                raise RuntimeError(f"{server_mode}: listener did not start\n{ready}{output}{diagnostics.read()}")

            client = subprocess.run(
                [*client_command, client_mode, str(port)],
                capture_output=True,
                text=True,
                timeout=12,
            )
            server_output, _ = server.communicate(timeout=10)
            if client.returncode or server.returncode:
                diagnostics.seek(0)
                raise RuntimeError(f"{server_mode}/{client_mode}: server={server.returncode}, "
                                   f"client={client.returncode}\n{server_output}{diagnostics.read()}"
                                   f"{client.stdout}{client.stderr}")
        finally:
            if server.poll() is None:
                server.kill()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("--client-executable", type=Path)
    parser.add_argument("--client-runner")
    parser.add_argument("--session", action="store_true")
    parser.add_argument("runner", nargs="*")
    args = parser.parse_intermixed_args()

    server = [*args.runner, str(args.executable.resolve())]
    client = server
    if args.client_executable:
        client = [args.client_runner] if args.client_runner else []
        client.append(str(args.client_executable.resolve()))

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    if args.session:
        subprocess.run([*client, "cancel", str(port)], timeout=12, check=True)
        run(server, client, port, "reject-config", "connect-different-config")
    else:
        run(server, client, port, "reject", "expect-rejection")
        run(server, client, port, "serve", "connect-different-config")
    run(server, client, port, "serve", "connect")
    run(server, client, port, "serve", "connect")


if __name__ == "__main__":
    main()
