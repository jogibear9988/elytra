"""Read the executable names emitted by native helper staging."""

import re


def helper_inventory(build):
    inventory = {}
    executables = set()
    for line in (build / "firefly-runtime-helpers.txt").read_text().splitlines():
        role, separator, executable = line.partition("|")
        if (
            not separator
            or not re.fullmatch(r"[A-Za-z][A-Za-z0-9]*", role)
            or not re.fullmatch(r"[A-Za-z][A-Za-z0-9-]*", executable)
            or role in inventory
            or executable in executables
        ):
            raise ValueError("Invalid native helper inventory entry")
        inventory[role] = executable
        executables.add(executable)
    if "WebContent" not in inventory:
        raise ValueError("The native helper inventory is missing the owned renderer")
    return inventory
