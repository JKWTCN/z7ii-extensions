"""Build the cumulative image using the self-contained extension sources."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from extensions.build_modules import (
    AUXILIARY, CORE, EXTENSIONS, FEATURES, SDK, SDK_INCLUDE_DIRS, build, build_wireless, main,
)


if __name__ == "__main__":
    main()
