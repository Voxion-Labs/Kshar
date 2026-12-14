# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Module execution entrypoint for ``python -m kshar``."""

from __future__ import annotations

import argparse
import importlib
import sys
from types import ModuleType

from kshar import ABI_VERSION, CACHE_LINE_BYTES, __version__, core_available


def _fallback_main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="kshar",
        description="Kshar numerical resilience and hardware-stress lab.",
    )
    parser.add_argument("--version", action="store_true", help="Print Kshar version and exit.")
    parser.add_argument("--info", action="store_true", help="Print runtime core status and exit.")
    args = parser.parse_args(argv)

    if args.version:
        print(f"kshar {__version__}")
        return 0
    if args.info:
        print(
            f"kshar {__version__} | core_available={core_available()} "
            f"| abi={ABI_VERSION} | cache_line={CACHE_LINE_BYTES}B"
        )
        return 0
    parser.print_help()
    return 0


def main(argv: list[str] | None = None) -> int:
    cli_app: ModuleType | None = None
    try:
        cli_app = importlib.import_module("kshar.cli.app")
    except ImportError:
        cli_app = None

    cli_main = getattr(cli_app, "main", None) if cli_app is not None else None
    if callable(cli_main):
        return int(cli_main(argv))
    return _fallback_main(argv)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
