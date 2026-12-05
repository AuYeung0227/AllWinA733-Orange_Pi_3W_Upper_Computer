"""在开发机从已部署的 SenseVoice INT8 图中取出 CTC 以前的全部节点。"""
import argparse
from pathlib import Path

import onnx
from onnx import TensorProto, helper, numpy_helper


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("model", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--encoder", action="store_true", help="另将最后编码块的前馈层交给 NPU")
    args = parser.parse_args()
    model = onnx.load(str(args.model))
    assert [value.name for value in model.graph.input] == ["x", "x_length", "language", "text_norm"]
    cut = "/encoder/tp_norm/Add_1_output_0"
    if args.encoder:
        cut = "/encoder/tp_encoders.19/Add_output_0"
        nodes = {n.name: n for n in model.graph.node}
        weights = {v.name: v for v in model.graph.initializer}
        # 归一化、残差和用于数值稳定的常数直接取自同一模型。
        for label, stem in (("ffn", "/encoder/tp_encoders.19/norm2"), ("final", "/encoder/tp_norm")):
            for name, op in (("gain", "Mul"), ("bias", "Add_1")):
                tensor = next(v for v in nodes[f"{stem}/{op}"].input if v in weights)
                array = numpy_helper.to_array(weights[tensor]).reshape(-1)
                assert len(array) == 512
                meta = model.metadata_props.add()
                meta.key = f"sg_{label}_{name}"
                meta.value = ",".join(format(float(value), ".9g") for value in array)
            epsilon = numpy_helper.to_array(nodes[stem + "/Constant_1"].attribute[0].t).item()
            assert abs(epsilon - 1e-5) < 1e-10
        residual = nodes["/encoder/tp_encoders.19/Constant_1"].attribute[0].t
        assert numpy_helper.to_array(residual).item() == 1

    assert any(cut in node.output for node in model.graph.node)
    needed = {cut}
    keep = []
    for node in reversed(model.graph.node):
        if needed.intersection(node.output):
            keep.append(node)
            needed.update(node.input)
    del model.graph.node[:]
    model.graph.node.extend(reversed(keep))
    initializers = [v for v in model.graph.initializer if v.name in needed]
    del model.graph.initializer[:]
    model.graph.initializer.extend(initializers)
    del model.graph.output[:]
    model.graph.output.extend([helper.make_tensor_value_info(cut, TensorProto.FLOAT, ["N", "T", 512])])
    del model.graph.value_info[:]
    onnx.checker.check_model(model)
    onnx.save(model, str(args.output))


if __name__ == "__main__":
    main()
