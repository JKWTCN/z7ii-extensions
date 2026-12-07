"""Build native Thumb modules with the extension packer."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
SDK = ROOT / "extensions" / "sdk"
sys.path.insert(0, str(ROOT))
from extensions.tools.module import HEADER, MAX_FILE, MAX_MEMORY, TARGET, build, from_elf, main, seal


if __name__ == "__main__":
    main()
