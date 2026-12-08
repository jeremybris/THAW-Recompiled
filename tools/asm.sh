#!/bin/bash
# Prints the PowerPC listing of a recompiled function from the comments in the generated code.
# Usage: tools/asm.sh sub_XXXXXXXX
cd "$(dirname "$0")/.." || exit 1
f=$(grep -l "^DEFINE_REX_FUNC($1)" generated/default/thaw_recomp.*.cpp | head -1)
awk -v s="DEFINE_REX_FUNC($1)" 'index($0,s){on=1;next} on&&/^DEFINE_REX_FUNC|^REX_FUNC/{exit} on&&/^loc_/{print} on&&/^\t\/\/ /{sub(/^\t\/\/ /,"  ");print}' "$f"
