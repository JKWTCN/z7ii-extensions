# V32 BirdEye 与 S4 的整图离线对照

本目录只提供电脑端评测。没有修改机内插件、菜单、编译选项或默认模型。V32 需要 BGR，S4 使用灰度。接入机身前还需要确认彩色取景输入、内存、延迟和连续追焦行为。

## 整图结果

从 120 张 iNaturalist 原图直接缩放得到各模型的输入，保留整个画面，无裁剪、无真值 ROI、无预先选鸟。照片标注的观察和上传日期均为 2026 年 12 月 19–20 日。样本按观察热度选取，限制横幅和尺寸，并按观察者与物种去重。拍摄日期来自观察记录，未独立核实。照片没有随仓库分发。

| 单帧路径 | 全集有输出 | 有框样本中有输出 | 落点进入任一整鸟框 | 有输出时框内占比 |
| --- | ---: | ---: | ---: | ---: |
| V32 BirdEye | 73/120 | 69/111 | 59/111 (53.2%) | 59/69 (85.5%) |
| S4 | 48/120 | 46/111 | 43/111 (38.7%) | 43/46 (93.5%) |

整鸟框是人工在 288×192 预览上标注的近似外接矩形，可包含背景，遮挡和多鸟图可能有漏标。9 张密集鸟群、足迹或边界难辨图片只计输出。其余图片每帧最多计一次，未输出计未命中。该指标不衡量整鸟框 IoU、光学合焦或追踪稳定性。标注时已看过早期眼点评测结果，属于探索性比较。

S4 对照基于 7b155674bf67b9d051f1f715f5eb8c1b6d4f2d76。以 384×256 灰度运行 bird_joint_detect 和单帧眼点门限，允许鸟头回退，忽略仅供续跟的 BODY_FOLLOW，未模拟时序、运动或栖鸟策略。V32 以 144×96 BGR 运行 35,120 字节的 INT8 权重，使用 Q31 缩放、固定阈值和目标分数加鸟眼分数排序。两者均返回一个归一化落点或空值。V32 用 CUB 眼点和教师伪标签训练，不能据此推断跨机身效果。

## 补充历史数据

| 模型 | 鸟眼 12px 命中率 ↑ | 落入眼框率 ↑ | 误报率 ↓ |
| --- | ---: | ---: | ---: |
| 本地 V32 BirdEye | 76.8% | 66.7% | 2.8% |
| 浮云战争 S4 | 47.4% | 39.0% | 12.0% |

历史结果使用 1,000 张 144×96 CUB 缓存图及 108 张无鸟标注帧。误报分别为 3/108 与 13/108。眼框由眼点和鸟身尺度生成。V32 曾用这组图选权重，S4 输入由低分辨率缓存放大。此表不适合推断原生画质下的胜负。另在上述原图中 76 张可辨眼点的子集，折算到 144×96 坐标，V32 与 S4 的 2px 命中分别为 6/76、22/76，12px 命中分别为 43/76、30/76。

## 复现

依赖 Python 3、NumPy、opencv-python 和 C 编译器。从仓库根目录运行。Windows 下可将 cc 换成 zig cc，并在可执行文件名后加 .exe。

~~~sh
python tools/bird_v32/birdeye.py photo.jpg
cc -O3 -Iextensions/sdk/core -Iextensions/plugins/bird_af tools/bird_v32/s4_frame.c -o s4_frame
python tools/bird_v32/compare.py images ./s4_frame results.json
~~~

frames.jsonl 中每行含 observation、photo、原图 SHA-256 和整鸟框列表。每框为左、上、右、下坐标。按 https://www.inaturalist.org/observations/{observation} 查看来源和许可。使用对应的原图 https://inaturalist-open-data.s3.amazonaws.com/photos/{photo}/original.jpg ，在 images 下以数字 photo ID 保存，不带后缀。脚本校验每张图，原作者撤回或修改原图时无法原样复现。历史缓存数据不包含在本次整图复现中。

## 完整权重、训练源码和导出校验

[training](training) 提供最佳轮次 ep02 的完整 FP32 模型参数及 BatchNorm 缓冲区、分支折叠、训练、校准、量化、Q31 推理和评测代码。部署权重在本目录的 v32_weights.bin 和 v32_meta.json。训练保存的是 EMA 折叠后的 state_dict，没有保存优化器或折叠前各分支的状态。

安装 PyTorch、NumPy、Pillow 和 opencv-python 后，从仓库根目录执行以下命令，无需训练图片。

~~~sh
python tools/bird_v32/training/verify.py
~~~

脚本严格加载 FP32 参数，使用 scales.json 重建 INT8 权重并逐字节核对，同时比较所有量化元数据。随后用合成输入执行一次反向传播和参数更新，检查折叠前后的输出。加载最佳权重请调用 model.load_birdeye()，它还会恢复 state_dict 未保存的八个折叠层的 BatchNorm eps。

| 文件 | SHA-256 |
| --- | --- |
| training/v32_birdeye_best.pt | 8f25281e1e6ae34f67730abfca3d5458ea97926424d3442f19cccbfce2e6190d |
| v32_weights.bin | 79ca2a39c266b31677f30fed35cda7ba6f411829d958e2e0180e98a7811e280e |

### 继续训练

运行 python tools/bird_v32/training/train.py 默认从已发布的 BirdEye 权重初始化，新建多分支及优化器。原实验以另一个通用 V32 预训练模型初始化，可用 --backbone 指定兼容的原始骨干参数。继续微调需要自备训练及评测数据。BIRDEYE_DATA 指向数据根目录，默认为当前目录下的 data。

- .local/af_birdeye/shards/*.z6s 存放鸟眼样本，同名 JSON 提供 count。小端文件头为 4sIHH（Z6S1、数量、144、96），每条 IHH（JPEG 字节数、框数、来源编号），接 JPEG 数据和若干 Bffff（类别、归一化中心 x/y、宽、高）。鸟眼类别为 2。
- .local/af_dataset/yolo_v7c_t_r2_cam1k 下放 images 和 labels，各含 train、val，使用 YOLO 格式。旧数据类别 0/1/2 对应飞机、车辆、船舶，训练时剔除含船舶的帧。历史报告的 ves 为旧评测标签。
- .local/af_real/ref_honest_holdout_clean.jsonl 每行提供 file（相对路径）、tier（aircraft、vehicle、vessel 或空值）以及正样本 bbox（左上角 x/y 和宽高，像素单位）。
- runs/edge_v32_birdeye/cub_holdout 放 144×96 的 ID.jpg 和 meta.json，后者为含 id 与 boxes 的对象数组，框格式同鸟眼样本。
- 输出写入新的 bird_training_output 目录。历史训练图、评测图及其他模型不随本次贡献发布。
