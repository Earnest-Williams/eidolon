"""Characters as QEMU QMP `send-key` chords on the guest's default US layout."""

from __future__ import annotations

from collections.abc import Callable
from typing import cast

import check_trial

require = cast(Callable[[bool, str], None], check_trial.require)

# fmt: off
PLAIN: dict[str, str] = {
    " ": "spc", "\r": "ret", "\n": "ret", "\t": "tab", "-": "minus",
    "=": "equal", "[": "bracket_left", "]": "bracket_right",
    "\\": "backslash", ";": "semicolon", "'": "apostrophe",
    "`": "grave_accent", ",": "comma", ".": "dot", "/": "slash",
}
SHIFTED: dict[str, str] = {
    "!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7",
    "*": "8", "(": "9", ")": "0", "_": "minus", "+": "equal",
    "{": "bracket_left", "}": "bracket_right", "|": "backslash",
    ":": "semicolon", '"': "apostrophe", "~": "grave_accent", "<": "comma",
    ">": "dot", "?": "slash",
}
# fmt: on


def chord(ch: str) -> list[str]:
    """The qcodes pressed together to type one ASCII character."""
    if ch.isascii() and (ch.islower() or ch.isdigit()):
        return [ch]
    if ch.isascii() and ch.isupper():
        return ["shift", ch.lower()]
    if ch in PLAIN:
        return [PLAIN[ch]]
    require(ch in SHIFTED, f"no US key for {ch!r}")
    return ["shift", SHIFTED[ch]]
