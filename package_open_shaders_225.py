"""Create a DBL receiver overlay from a compatible Open Shaders Lighting.hlsl."""

import argparse
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile


DECLARATION = re.compile(
    rb"^[ \t]*Texture2D\s*<\s*float4\s*>\s+TexShadowMaskSampler\s*:"
    rb"\s*register\s*\(\s*t14\s*\)\s*;[ \t]*(?=\r?$)",
    re.MULTILINE,
)
RECEIVER = re.compile(
    rb"\bif\s*\(\s*inWorld\s*&&\s*!inReflection\s*\)\s*\{"
    rb"\s*\[\s*branch\s*\]\s*if\s*\(\s*light\.lightFlags\s*&"
    rb"\s*LightLimitFix::LightFlags::Shadow\s*\)\s*\{"
    rb"\s*shadowComponent\s*=\s*LightLimitFix::GetShadowLightShadow\("
    rb"\s*light\.shadowMapIndex\s*,[^;]*\);"
    rb"\s*\r?\n(?P<indent>[ \t]*)(?P<apply>lightShadow\s*\*=\s*shadowComponent\s*;)"
    rb"\s*\}"
)
COMMENT_OR_STRING = re.compile(rb'"(?:[^"\\]|\\.)*"|/\*[\s\S]*?\*/|//[^\r\n]*')
OVERLAY_INCLUDE = b"DBL/OpenShaders225DBL.hlsli"


def patch_receiver(lighting):
    # Match shader code while preserving the original byte offsets.
    code = COMMENT_OR_STRING.sub(
        lambda match: re.sub(rb"[^\r\n]", b" ", match[0]) if match[0].startswith(b"/") else match[0],
        lighting,
    )
    if OVERLAY_INCLUDE in code or b"DBLOpenPointTransmission" in code:
        raise ValueError("Use the unpatched Open Shaders Lighting.hlsl")
    if re.search(rb"\bregister\s*\(\s*t11[56]\s*\)", code):
        raise ValueError("The native shader already declares a DBL receiver slot")
    declarations, receivers = list(DECLARATION.finditer(code)), list(RECEIVER.finditer(code))
    if len(declarations) != 1 or len(receivers) != 1 or declarations[0].end() >= receivers[0].start():
        raise ValueError("Missing an unambiguous Open Shaders point-light receiver")

    newline = b"\r\n" if b"\r\n" in lighting else b"\n"
    declaration_end = declarations[0].end()
    receiver_end = receivers[0].end("apply")
    includes = newline.join((b"", b"#if defined(LIGHT_LIMIT_FIX)",
                             b'#include "' + OVERLAY_INCLUDE + b'"', b"#endif"))
    apply = newline + receivers[0]["indent"] + (
        b"lightShadow *= DBLOpenPointTransmission(light.positionWS[eyeIndex].xyz + "
        b"worldPositionOffset, light.radius, int2(input.Position.xy));"
    )
    return (lighting[:declaration_end] + includes + lighting[declaration_end:receiver_end]
            + apply + lighting[receiver_end:])


def package(lighting_path, output):
    patched = patch_receiver(lighting_path.read_bytes())
    source = Path(__file__).with_name("OpenShaders225DBL.hlsli")
    with ZipFile(output, "x", ZIP_DEFLATED) as archive:
        archive.writestr("Shaders/Lighting.hlsl", patched)
        archive.write(source, "Shaders/DBL/OpenShaders225DBL.hlsli")
        archive.writestr("README.txt", "DBL point-light shadows for Open Shaders.\n"
                         "Enable after the Open Shaders installation used to generate this overlay.\n"
                         "Regenerate from the active unpatched Lighting.hlsl when it changes.\n"
                         "Disable the overlay before switching shader frameworks.\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lighting", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    package(args.lighting, args.output)
