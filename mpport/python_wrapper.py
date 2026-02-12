#!/usr/bin/env python3
import os
import runpy
import subprocess
import sys


def run_makeqstrdefs_single(script, args):
    import multiprocessing
    import multiprocessing.dummy

    class _SequentialPool:
        def __init__(self, processes=None):
            self._processes = processes

        def imap(self, func, iterable):
            for item in iterable:
                yield func(item)

    multiprocessing.cpu_count = lambda: 1
    multiprocessing.dummy.Pool = _SequentialPool

    sys.argv = [script] + args
    try:
        runpy.run_path(script, run_name="__main__")
        return 0
    except SystemExit as exc:
        code = exc.code
        if code is None:
            return 0
        if isinstance(code, int):
            return code
        print(code, file=sys.stderr)
        return 1


def main():
    if len(sys.argv) < 2:
        print("usage: python_wrapper.py <script> [args...]", file=sys.stderr)
        return 2

    script = sys.argv[1]
    args = sys.argv[2:]

    if os.path.basename(script) == "makeqstrdefs.py":
        return run_makeqstrdefs_single(script, args)

    proc = subprocess.run([sys.executable, script, *args])
    return proc.returncode


if __name__ == "__main__":
    raise SystemExit(main())
