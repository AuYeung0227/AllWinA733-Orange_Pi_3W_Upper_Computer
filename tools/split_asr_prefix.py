"""在开发机从已部署的 SenseVoice INT8 图中取出 CTC 以前的全部节点。"""
import argparse
import copy
from pathlib import Path

import onnx
from onnx import TensorProto, helper, numpy_helper


# 作用  从转写网络提取整句运行的 CPU 词表子图。
# 输入  已加载的 ONNX 模型与输出路径。
# 输出  校验并保存词表 ONNX 文件。
def export_cpu_ctc(model, output):
    """从原 INT8 图保留激活量化、矩阵乘法和偏置，一次返回整句的词号。"""
    boundary = "/encoder/tp_norm/Add_1_output_0"
    needed = {"logits"}
    selected = []
    for original in reversed(model.graph.node):
        if boundary in original.output or not needed.intersection(original.output):
            continue
        node = copy.deepcopy(original)
        selected.append(node)
        needed.update(node.input)
        for i, name in enumerate(node.input):
            if name == boundary:
                node.input[i] = "features"
    if boundary not in needed:
        raise ValueError("CTC 未连接到预期的编码器输出")
    nodes = list(reversed(selected))
    nodes.append(helper.make_node("ArgMax", ["logits"], ["ids"], axis=-1, keepdims=0))
    graph = helper.make_graph(
        nodes, "sensevoice_int8_ctc_ids",
        [helper.make_tensor_value_info("features", TensorProto.FLOAT, [1, "T", 512])],
        [helper.make_tensor_value_info("ids", TensorProto.INT64, [1, "T"])],
        [value for value in model.graph.initializer if value.name in needed],
    )
    head = helper.make_model(graph, opset_imports=list(model.opset_import))
    head.ir_version = model.ir_version
    onnx.checker.check_model(head)
    onnx.save(head, str(output))


# 作用  从转写模型导出指定边界以前的子图。
# 输入  命令行给定的模型、输出及可选的编码或词表设置。
# 输出  写出经校验的前段模型，按选项另存 CPU 词表。
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("model", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--encoder", action="store_true", help="另将最后编码块的前馈层交给 NPU")
    parser.add_argument("--cpu-ctc", type=Path, help="同时导出可按整句在 CPU 执行的 INT8 词表层")
    args = parser.parse_args()
    if args.output.resolve() == args.model.resolve():
        parser.error("前缀须另存，原模型还用于 CPU 参照及提取词表")
    model = onnx.load(str(args.model))
    assert [value.name for value in model.graph.input] == ["x", "x_length", "language", "text_norm"]
    if args.cpu_ctc:
        if args.cpu_ctc.resolve() in (args.model.resolve(), args.output.resolve()):
            parser.error("CTC、原模型和前缀须使用不同文件")
        export_cpu_ctc(model, args.cpu_ctc)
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
