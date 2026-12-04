import os
import sublime_plugin

# Pairs whose names don't match. Other files switch by name.
PAIRS = {
    "platform.h": "msvc.c",
    "msvc.c": "platform.h",
    "posix.c": "platform.h",
}


class SwitchPairCommand(sublime_plugin.WindowCommand):
    def run(self):
        view = self.window.active_view()
        path = view.file_name() if view else None
        if path:
            folder, name = os.path.split(path)
            other = os.path.join(folder, PAIRS.get(name, ""))
            if os.path.isfile(other):
                self.window.open_file(other)
                return
        self.window.run_command("switch_file", {"extensions": ["c", "h"]})
