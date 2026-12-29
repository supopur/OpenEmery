"""Shader declarations and definitions were generated from the shader sources as they are now. No tools needed."""
import importlib.util
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("compiler", ROOT / "tools" / "compile_shaders.py")
compiler = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compiler)

digest = compiler.sources_digest()
for path in (compiler.OUT, compiler.SOURCE):
    with path.open(encoding="utf-8") as generated:
        recorded = [generated.readline() for _ in range(2)][1].strip()
    assert recorded == "// sources " + digest, (
        f"{path.name} is stale: run python3 -I tools/compile_shaders.py")

# Every descriptor must have exactly one definition. The native query backends
# use the arrays directly, so their declarations are checked separately.
header = compiler.OUT.read_text(encoding="utf-8")
source = compiler.SOURCE.read_text(encoding="utf-8")
assert "Spirv[] =" not in header and "Msl[] =" not in header
declarations = re.findall(r"^extern const (ShaderCode|ComputeCode) (\w+);", header, re.M)
definitions = re.findall(r"^constinit const (ShaderCode|ComputeCode) (\w+)\{", source, re.M)
assert declarations and sorted(declarations) == sorted(definitions)
assert len(set(declarations)) == len(declarations)
for path in compiler.SHADERS.glob("*.query"):
    name = compiler.ident(path)
    assert f"extern const std::uint8_t k{name}Spirv[" in header
    assert f"extern const char k{name}Msl[];" in header
