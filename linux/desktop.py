"""Hyprland shortcut and Wayland clipboard integration."""

import json
import logging
import re
import shlex
import subprocess
import sys
import uuid


MODIFIERS = {"CTRL": 4, "ALT": 8, "SHIFT": 1, "SUPER": 64}
MODIFIER_KEYS = {
    "CTRL": ("Control_L", "Control_R"),
    "ALT": ("Alt_L", "Alt_R"),
    "SHIFT": ("Shift_L", "Shift_R"),
    "SUPER": ("Super_L", "Super_R"),
}
WINDOW = re.compile(r"0x[0-9a-f]+", re.IGNORECASE)


def hyprctl(*args):
    result = subprocess.run(["hyprctl", *args], capture_output=True, text=True, timeout=4, check=True)
    output = result.stdout.strip()
    if args[0] == "eval" and output != "ok":
        raise RuntimeError("Hyprland rejected the request")
    return output


def active_window():
    address = json.loads(hyprctl("-j", "activewindow")).get("address", "")
    return address if WINDOW.fullmatch(address) else None


def shortcut_parts(text):
    keys = [part.strip().upper() for part in text.split("+")]
    mods = {"CTRL" if key == "CONTROL" else "SUPER" if key in ("WIN", "META") else key
            for key in keys[:-1]}
    key = keys[-1]
    function = re.fullmatch(r"F([1-9]|1[0-9]|2[0-4])", key)
    if (mods - MODIFIERS.keys() or not (function or re.fullmatch(r"[A-Z0-9]|SPACE", key))
            or (not function and not (mods & {"CTRL", "ALT", "SUPER"}))):
        raise ValueError("Use Ctrl, Alt, or Super with a letter, digit or Space; or use F1–F24.")
    ordered = [mod for mod in MODIFIERS if mod in mods]
    return " + ".join([*ordered, key]), sum(MODIFIERS[mod] for mod in mods), key


class Shortcut:
    def __init__(self, socket_path):
        self.socket_path = socket_path
        self.binding = None
        self.generation = None
        self.last_event = 0

    def apply(self, text):
        binding, mask, key = shortcut_parts(text)
        binds = json.loads(hyprctl("-j", "binds"))
        if any(item.get("modmask") == mask and item.get("key", "").upper() == key
               and item.get("description") != "Govori push-to-talk" and not item.get("submap")
               for item in binds):
            raise ValueError("This shortcut is already used by Hyprland.")

        generation = uuid.uuid4().hex
        helper = ('import socket,sys;s=socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM);'
                  's.sendto(sys.argv[2].encode(),sys.argv[1])')
        command = shlex.join([sys.executable, "-c", helper, str(self.socket_path)]) + " "
        key_literal = json.dumps(binding)
        modifier_checks = [
            "(" + " or ".join(f"hl.is_key_down({json.dumps(key)})" for key in MODIFIER_KEYS[mod]) + ")"
            for mod in binding.split(" + ")[:-1]
        ]
        modifiers_held = " and ".join(modifier_checks) or "true"
        # Keep handles so exit/rebinding removes only the bindings owned by Govori.
        hyprctl("eval", f"""
            if _G.govori_ptt then
                for _, handle in ipairs(_G.govori_ptt) do handle:unbind() end
            end
            local handles = {{}}
            _G.govori_ptt = handles
            local serial = 0
            local held = false
            local command = {json.dumps(command, ensure_ascii=False)}
            local function signal(action)
                hl.exec_cmd(command .. "{generation}:" .. serial .. ":" .. action)
            end
            local function stop()
                if not held then return end
                held = false
                signal("release")
            end
            local function watch_modifiers(expected)
                if not held or serial ~= expected or _G.govori_ptt ~= handles then return end
                if not ({modifiers_held}) then stop(); return end
                hl.timer(function() watch_modifiers(expected) end, {{timeout = 40, type = "oneshot"}})
            end
            table.insert(handles, hl.bind({key_literal}, function()
                if held then return end
                held = true
                serial = serial + 1
                signal("press")
                if {str(bool(modifier_checks)).lower()} then
                    local expected = serial
                    hl.timer(function() watch_modifiers(expected) end, {{timeout = 40, type = "oneshot"}})
                end
            end, {{description = "Govori push-to-talk"}}))
            table.insert(handles, hl.bind({key_literal}, stop, {{description = "Govori push-to-talk", release = true}}))
        """)
        self.binding, self.generation, self.last_event = binding, generation, 0
        logging.info("shortcut_registered")
        return binding

    def event(self, data):
        try:
            generation, serial, action = data.decode("ascii").split(":")
            order = int(serial) * 2 + (action == "release")
        except (ValueError, UnicodeError):
            return None
        if generation != self.generation or action not in ("press", "release") or order <= self.last_event:
            return None
        self.last_event = order
        return action

    def close(self):
        try:
            hyprctl("eval", """
                if _G.govori_ptt then
                    for _, handle in ipairs(_G.govori_ptt) do handle:unbind() end
                    _G.govori_ptt = nil
                end
            """)
        except (RuntimeError, OSError, subprocess.SubprocessError):
            logging.warning("shortcut_unregister_failed")


def copy(text):
    subprocess.run(["wl-copy", "--type", "text/plain;charset=utf-8"], input=text.encode(),
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=2, check=True)


def paste(target, text):
    if not target or active_window() != target:
        return "focus_changed"
    selection = subprocess.run(["wl-paste", "--no-newline"], capture_output=True, timeout=1, check=True)
    if selection.stdout != text.encode():
        return "clipboard_changed"
    hyprctl("eval", f'hl.dispatch(hl.dsp.send_shortcut({{window="address:{target}", mods="CTRL", key="v"}}))')
    return "sent"
