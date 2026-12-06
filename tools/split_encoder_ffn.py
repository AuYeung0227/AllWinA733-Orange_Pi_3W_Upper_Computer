"""取出 SenseVoice 最后一个编码块的两层前馈网络及 ReLU，从同一份训练权重导出。"""
import argparse

import numpy as np
import onnx
from onnx import helper, numpy_helper, TensorProto


# 作用  取出转写编码器指定的前馈网络供工具链转换。
# 输入  命令行给定的原始 ONNX 和输出路径。
# 输出  写出抽取的编码器子图。
def main():
    options = argparse.ArgumentParser()
    options.add_argument("model")
    options.add_argument("output")
    args = options.parse_args()
    original = onnx.load(args.model)
    nodes = {n.name: n for n in original.graph.node}
    tensors = {v.name: v for v in original.graph.initializer}
    graph_nodes, weights = [], []
    source = "features"
    width = 512
    for i in (1, 2):
        stem = f"/encoder/tp_encoders.19/feed_forward/w_{i}"
        mat, add = nodes[stem + "/MatMul"], nodes[stem + "/Add"]
        matrix = numpy_helper.to_array(tensors[mat.input[1]]).T
        bias = numpy_helper.to_array(tensors[next(v for v in add.input if v != mat.output[0])])
        out, size = matrix.shape
        if size != width or bias.shape != (out,):
            raise ValueError("权重形状与该前馈层不匹配")
        weights.extend([numpy_helper.from_array(np.ascontiguousarray(matrix.reshape(out, size, 1, 1)), f"w{i}"),
                        numpy_helper.from_array(bias.reshape(-1).copy(), f"b{i}")])
        dest = "before_relu" if i == 1 else "scores"
        graph_nodes.append(helper.make_node("Conv", [source, f"w{i}", f"b{i}"], [dest], kernel_shape=[1, 1]))
        if i == 1:
            assert nodes["/encoder/tp_encoders.19/feed_forward/activation/Relu"].input[0] == add.output[0]
            source = "after_relu"
            graph_nodes.append(helper.make_node("Relu", [dest], [source]))
        width = out
    assert width == 512
    graph = helper.make_graph(graph_nodes, "trained_last_encoder_ffn",
                              [helper.make_tensor_value_info("features", TensorProto.FLOAT, [1, 512, 1, 1])],
                              [helper.make_tensor_value_info("scores", TensorProto.FLOAT, [1, 512, 1, 1])], weights)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 11)])
    model.ir_version = 7
    onnx.checker.check_model(model)
    onnx.save(model, args.output)


if __name__ == "__main__":
    main()
