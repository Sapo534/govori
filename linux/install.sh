#!/usr/bin/env bash
set -euo pipefail

source_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
data_dir=${XDG_DATA_HOME:-"$HOME/.local/share"}
prefix="$data_dir/govori-linux"
models="$prefix/models"
applications="$data_dir/applications"

for program in python3 sha256sum pw-record wl-copy wl-paste hyprctl; do
    if ! command -v "$program" >/dev/null; then
        printf 'Missing program: %s\n' "$program" >&2
        exit 1
    fi
done

mkdir -p "$prefix/app" "$models/silero" "$applications"
if [[ ! -x "$prefix/venv/bin/python" ]]; then
    python3 -m venv "$prefix/venv"
fi
"$prefix/venv/bin/python" -m pip --disable-pip-version-check install --only-binary=:all: \
    -r "$source_dir/requirements.txt"

download() {
    local url=$1 destination=$2 checksum=$3 bundled part
    if [[ -f "$destination" ]] &&
       printf '%s  %s\n' "$checksum" "$destination" | sha256sum --check --status; then
        return
    fi
    part="$destination.part"
    bundled="$source_dir/models/${destination#"$models"/}"
    if [[ -f "$bundled" ]]; then
        cp -- "$bundled" "$part"
    else
        curl -fL --retry 2 "$url" -o "$part"
    fi
    printf '%s  %s\n' "$checksum" "$part" | sha256sum --check
    mv -- "$part" "$destination"
}

gigaam=https://huggingface.co/istupakov/gigaam-v4-onnx/resolve/a4c476374f33b39f014838dc0e7fb2232e4700d0
silero=https://huggingface.co/istupakov/silero-vad-onnx/resolve/cc801f548a0f17257006cf52ee319725ad7d0512
download "$gigaam/v4_ctc.int8.onnx" "$models/v4_ctc.int8.onnx" 0baf443323183ebd8570fdf22c2221820dd37a2d4f2e22cd44ba53c35ea7479a
download "$gigaam/config.json" "$models/config.json" b59c9ed104261ee91ae634e545cded67dd351c9cb80613b54d1fcdd7965eb1a3
download "$gigaam/v4_ctc_e2e_vocab.txt" "$models/v4_ctc_e2e_vocab.txt" c6a37fab667d53c37e66835c90083808daa116c3993c5e93ce518b5a3896de6e
download "$gigaam/LICENSE.txt" "$models/LICENSE.txt" d02ed0afc408cb4ed5eb34b233096ad8c3db8b6751cd9385276a6725dbf92925
download "$silero/silero_vad.onnx" "$models/silero/silero_vad.onnx" f6f4407b41e05e277e7f5cfd9b9ae957b1dfe763c6076a934734c0b448e09b31
download "$silero/config.json" "$models/silero/config.json" 1094039d370c82889582ba739a3d1caac5754c8b3a17a66a534200c9f72086e2
download "$silero/LICENSE.txt" "$models/silero/LICENSE.txt" 2e63e9a38b6e8fc0c7bc37ce174caca1862870856c6daf5697cfb785e925520b

install -m 0644 "$source_dir"/{govori,desktop}.py "$source_dir/../gigaam/engine.py" "$prefix/app/"
install -m 0644 "$source_dir/../icon.svg" "$prefix/"
install -m 0755 "$source_dir/launcher.sh" "$prefix/govori"

cat > "$applications/govori-linux.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Govori (GigaAM v4)
Comment=Offline push-to-talk dictation
Exec="$prefix/govori"
Icon=$prefix/icon.svg
Terminal=false
Categories=Utility;Accessibility;
EOF

printf 'Installed Govori: %s/govori\n' "$prefix"
