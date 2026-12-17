#!/bin/sh
# stage-sdk.sh - monta o Dart do SODOS em dart/build/sdk/DART (copie para D:\DART):
#
#   DARTAOT.EXE, GENSNAP.EXE              (build-dart.sh)
#   DARTC.BAT                             (dart/sdk)
#   snapshots/gen_kernel_aot.dart.snapshot, dart2js_aot.dart.snapshot
#   lib/_internal/vm_platform_product.dill, vm_platform.dill
#
# Os snapshots e os .dill vem do SDK linux-x64 de referencia do mesmo commit
# (build-dart.sh sdk). Com "instala", copia tambem para /d/DART.
set -e
D=$(cd "$(dirname "$0")/.." && pwd)
SDK=${DART_SRC:-$HOME/dartsrc/sdk}
REF=$SDK/out/ReleaseX64/dart-sdk
O=$D/build/sdk/DART
for f in "$D/build/DARTAOT.EXE" "$D/build/GENSNAP.EXE" \
         "$REF/bin/snapshots/gen_kernel_aot.dart.snapshot" \
         "$REF/lib/_internal/vm_platform_product.dill"; do
  [ -f "$f" ] || { echo "stage-sdk: falta $f (rode build-dart.sh sdk)"; exit 1; }
done
rm -rf "$O"
mkdir -p "$O/snapshots" "$O/lib/_internal"
cp "$D/build/DARTAOT.EXE" "$D/build/GENSNAP.EXE" "$D/sdk/DARTC.BAT" "$O/"
cp "$REF/bin/snapshots/gen_kernel_aot.dart.snapshot" "$REF/bin/snapshots/dart2js_aot.dart.snapshot" "$O/snapshots/"
cp "$REF/lib/_internal/vm_platform_product.dill" "$REF/lib/_internal/vm_platform.dill" "$O/lib/_internal/"
du -sh "$O"
if [ "$1" = instala ]; then
  mkdir -p /d/DART
  cp -r "$O/." /d/DART/
  echo "stage-sdk: instalado em D:\\DART"
fi
