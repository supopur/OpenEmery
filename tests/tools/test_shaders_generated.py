"""shaders.generated.hpp was generated from the shader sources as they are now. No tools needed."""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("compiler", ROOT / "tools" / "compile_shaders.py")
compiler = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compiler)

with compiler.OUT.open(encoding="utf-8") as header:
    recorded = [header.readline() for _ in range(2)][1].strip()
assert recorded == "// sources " + compiler.sources_digest(), (
    "src/drivers/src/shaders.generated.hpp is stale: run python3 -I tools/compile_shaders.py")
