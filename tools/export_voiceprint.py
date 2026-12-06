"""在开发机导出固定长度的中文 ReDimNet2，板端业务只使用 C 运行时。"""
import argparse
from pathlib import Path
import sys

import numpy as np
import onnx
import onnxruntime as ort
import torch


# 作用  从官方声纹网络和权重导出 ONNX。
# 输入  命令行提供的源码、权重、输出路径及算子集版本。
# 输出  写出导出的声纹模型，输入或导出错误会终止命令。
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path, help="PalabraAI/redimnet2 源码目录")
    parser.add_argument("weight", type=Path, help="官方中文训练集 lm 权重")
    parser.add_argument("output", type=Path, help="生成的 ONNX 文件")
    parser.add_argument("--opset", type=int, choices=(13, 17), default=17,
                        help="13 将部分归一化拆为基础算子，可用于测试厂商转换器")
    args = parser.parse_args()
    sys.path.insert(0, str(args.source.resolve()))
    from redimnet2.redimnet2 import ReDimNet2Wrap

    torch.set_num_threads(1)
    checkpoint = torch.load(args.weight, map_location="cpu", weights_only=True)
    model = ReDimNet2Wrap(**checkpoint["model_config"]).eval()
    model.load_state_dict(checkpoint["state_dict"], strict=True)
    # 固定 3.2 秒，声学前处理、时间池化及网络权重与作者实现一起导出。
    torch.manual_seed(173)
    waveform = torch.randn(1, 51200) * 0.04
    with torch.no_grad():
        expected = model(waveform).detach().numpy().reshape(-1)
        torch.onnx.export(model, waveform, str(args.output), opset_version=args.opset,
                          do_constant_folding=True, dynamo=False,
                          input_names=["waveform"], output_names=["embedding"])
    onnx.checker.check_model(str(args.output))
    options = ort.SessionOptions()
    options.intra_op_num_threads = 1
    runtime = ort.InferenceSession(str(args.output), options, providers=["CPUExecutionProvider"])
    actual = runtime.run(None, {"waveform": waveform.numpy()})[0].reshape(-1)
    cosine = float(actual @ expected / (np.linalg.norm(actual) * np.linalg.norm(expected)))
    if not np.isfinite(cosine) or cosine < 0.999:
        raise RuntimeError(f"导出后向量与原模型不符，cosine={cosine}")
    print(f"file={args.output.name} bytes={args.output.stat().st_size} dim={actual.size} cosine={cosine:.8f}")


if __name__ == "__main__":
    main()
