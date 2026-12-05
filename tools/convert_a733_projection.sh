#!/bin/bash
# 在全志 v2.0.10.2 容器内转换。用独立工作目录防止覆盖其他模型。
set -eo pipefail
if [ "$#" != 3 ]; then
    echo '用法：bash convert_a733_projection.sh speaker|asr|encoder 输入.onnx 输出.nb' >&2
    exit 2
fi
case "$1" in
    speaker) dim=4032 ;;
    asr|encoder) dim=512 ;;
    *) exit 2 ;;
esac
input=$(realpath -e "$2")
output=$(realpath -m "$3")
[ ! -e "$output" ] || { echo '输出已存在，请指定新的文件名。' >&2; exit 1; }
export ACUITY_PATH=/root/acuity-toolkit-whl-6.30.22/bin
export VIV_SDK=/root/Vivante_IDE/VivanteIDE5.11.0/cmdtools
source /sdk/scripts/pegasus_setup.sh v3
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
python3 "$ACUITY_PATH/pegasus.py" import onnx --model "$input" --inputs features \
    --input-size-list "$dim,1,1" --outputs scores --output-model model.json --output-data model.data
python3 - "$dim" <<'PY'
import json, sys, yaml
with open('model.json') as stream:
    layers = json.load(stream)['Layers']
with open('/sdk/models/lenet/lenet_inputmeta.yml') as stream:
    meta = yaml.safe_load(stream)
port = meta['input_meta']['databases'][0]['ports'][0]
port.update(lid=next(k for k, v in layers.items() if v['op'].lower() == 'input'),
            category='undefined', shape=[1, int(sys.argv[1]), 1, 1],
            preprocess={'preproc_node_params': {'add_preproc_node': False, 'preproc_type': 'TENSOR'}})
with open('meta.yml', 'w') as out:
    yaml.safe_dump(meta, out)
PY
python3 "$ACUITY_PATH/pegasus.py" export ovxlib --model model.json --model-data model.data \
    --dtype float --with-input-meta meta.yml --target-ide-project linux64 --output-path wksp/head \
    --pack-nbg-unify --optimize "$VSIMULATOR_CONFIG" --viv-sdk "$VIV_SDK"
test -s wksp_nbg_unify/network_binary.nb
# 成功后的同目录临时文件可保证完整模型一次发布，下游看不到半份网络。
ready=$(mktemp "$(dirname "$output")/.smartglass-nb.XXXXXX")
trap 'rm -rf -- "$work"; rm -f -- "$ready"' EXIT
cp wksp_nbg_unify/network_binary.nb "$ready"
chmod 644 "$ready"
ln -- "$ready" "$output"
sha256sum "$output"
