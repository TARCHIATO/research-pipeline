"""Translate GitHub Markdown math delimiters for Doxygen without changing LaTeX."""

from pathlib import Path
import re
import sys

if __name__ == "__main__":
    path = Path(sys.argv[1])
    text = path.read_text()
    if path.suffix.lower() == ".md":
        text = re.sub(
            r"\$\$(.*?)\$\$", lambda m: "\\f[" + m.group(1) + "\\f]", text, flags=re.S
        )
        text = re.sub(
            r"(?<!\\)\$([^$\n]+?)(?<!\\)\$",
            lambda m: "\\f$" + m.group(1) + "\\f$",
            text,
        )
    sys.stdout.write(text)
