"""开发机工具。取出训练好的声纹或 CTC 投影，生成厂商可导入的固定形状 ONNX。"""
import argparse
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper


# 作用  提取声纹或转写模型的末端投影。
# 输入  命令行指定模型类型、模型、输出和可选前缀路径。
# 输出  写出独立投影，可另存移除投影的前段网络。
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kind", choices=("speaker", "asr"))
    parser.add_argument("model", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--prefix", type=Path, help="另存去掉末端投影的同一浮点模型")
    args = parser.parse_args()
    graph = onnx.load(str(args.model))
    nodes = graph.graph.node
    initializers = {tensor.name: tensor for tensor in graph.graph.initializer}
    if args.kind == "speaker":
        linear = next(node for node in nodes if node.name == "/linear/Gemm")
        assert linear.op_type == "Gemm"
        assert {a.name: helper.get_attribute_value(a) for a in linear.attribute}.get("transB") == 1
        weights = numpy_helper.to_array(initializers[linear.input[1]])
        bias = numpy_helper.to_array(initializers[linear.input[2]])
    else:
        linear = next(node for node in nodes if node.name == "/ctc_lo/MatMul")
        bias_add = next(node for node in nodes if node.name == "/ctc_lo/Add")
        weights = numpy_helper.to_array(initializers[linear.input[1]]).T
        bias = numpy_helper.to_array(initializers[next(n for n in bias_add.input if n != linear.output[0])])
    outputs, inputs = weights.shape
    assert bias.size == outputs
    layer = helper.make_node("Conv", ["features", "weight", "bias"], ["scores"], kernel_shape=[1, 1])
    result = helper.make_model(helper.make_graph(
        [layer], "trained_projection", [helper.make_tensor_value_info("features", TensorProto.FLOAT, [1, inputs, 1, 1])],
        [helper.make_tensor_value_info("scores", TensorProto.FLOAT, [1, outputs, 1, 1])],
        [numpy_helper.from_array(np.ascontiguousarray(weights.reshape(outputs, inputs, 1, 1)), "weight"),
         numpy_helper.from_array(np.ascontiguousarray(bias.reshape(-1)), "bias")]),
        opset_imports=[helper.make_opsetid("", 11)])
    result.ir_version = 7
    onnx.checker.check_model(result)
    onnx.save(result, str(args.output))
    if args.prefix:
        output_name = linear.input[0]
        # 复制原模型的前半段，保留原始前处理和全部训练参数。
        keep = {output_name}
        retained = []
        for node in reversed(nodes):
            if keep.intersection(node.output):
                retained.append(node)
                keep.update(node.input)
        del graph.graph.node[:]
        graph.graph.node.extend(reversed(retained))
        saved = [value for value in graph.graph.initializer if value.name in keep]
        del graph.graph.initializer[:]
        graph.graph.initializer.extend(saved)
        del graph.graph.output[:]
        shape = [1, inputs] if args.kind == "speaker" else ["N", "T", inputs]
        graph.graph.output.extend([helper.make_tensor_value_info(output_name, TensorProto.FLOAT, shape)])
        del graph.graph.value_info[:]
        onnx.checker.check_model(graph)
        onnx.save(graph, str(args.prefix))
    print(f"{args.kind} inputs={inputs} outputs={outputs} prefix_tensor={linear.input[0]}")


if __name__ == "__main__":
    main()
