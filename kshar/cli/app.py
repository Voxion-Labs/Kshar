# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

"""Unified root CLI dispatcher for all ``kshar <subcommand>`` invocations."""

from __future__ import annotations

import argparse
import importlib
import sys
from collections.abc import Callable

from kshar import ABI_VERSION, CACHE_LINE_BYTES, __version__, core_available
from kshar.cli import cmd_fault, cmd_info, cmd_stress
from kshar.exceptions import KsharError

CommandHandler = Callable[[argparse.Namespace], int]

_OPTIONAL_COMMAND_MODULES = (
    "kshar.cli.cmd_ml",
    "kshar.cli.cmd_matrix",
    "kshar.cli.cmd_repro",
    "kshar.cli.cmd_plugin",
    "kshar.cli.cmd_diff",
    "kshar.cli.cmd_ui",
)


def build_parser() -> tuple[argparse.ArgumentParser, dict[str, CommandHandler]]:
    """Build the unified ``kshar`` CLI parser and subcommand handler dispatch table."""
    parser = argparse.ArgumentParser(
        prog="kshar",
        description=(
            "Kshar numerical resilience, silent data corruption, and hardware-stress lab."
        ),
    )
    parser.add_argument("--version", action="store_true", help="Print Kshar version and exit.")
    parser.add_argument(
        "--info", action="store_true", help="Print compact runtime summary and exit."
    )

    subparsers = parser.add_subparsers(dest="command", metavar="<subcommand>")
    handlers: dict[str, CommandHandler] = {}

    for core_mod in (cmd_info, cmd_fault, cmd_stress):
        handlers.update(core_mod.register_commands(subparsers))

    for mod_name in _OPTIONAL_COMMAND_MODULES:
        try:
            opt_mod = importlib.import_module(mod_name)
        except ImportError:
            continue
        reg_fn = getattr(opt_mod, "register_commands", None)
        if callable(reg_fn):
            extra = reg_fn(subparsers)
            if isinstance(extra, dict):
                handlers.update(extra)

    return parser, handlers


def main(argv: list[str] | None = None) -> int:
    """Entrypoint registered for the ``kshar`` console script and ``python -m kshar``."""
    parser, handlers = build_parser()
    args = parser.parse_args(argv)

    if bool(args.version):
        print(f"kshar {__version__}")
        return 0
    if bool(args.info):
        print(
            f"kshar {__version__} | core_available={core_available()} "
            f"| abi={ABI_VERSION} | cache_line={CACHE_LINE_BYTES}B"
        )
        return 0

    cmd = getattr(args, "command", None)
    if cmd is None or cmd not in handlers:
        parser.print_help()
        return 0

    try:
        return int(handlers[str(cmd)](args))
    except (KsharError, ValueError) as exc:
        print(f"kshar error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
