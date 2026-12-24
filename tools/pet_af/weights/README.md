# 猫狗 AF 离线权重

本目录保存 `tools/pet_af` 报告中实际训练、评测所用的权重，使审阅者不必先重新训练或下载 FLW 图片即可检查模型、复现离线评测。它们仍是**离线研究权重**，没有接入机内菜单或宿主固件，也没有在 Z 7II 上验证过耗时、功耗或连续对焦。

文件清单、字节数和 SHA-256 见 [manifest.json](manifest.json)。权重来自训练代码提交 `136037aab04b7aadb85e7624d80e533edc2eda10`，相关代码在合入当前上游主线后未改动。

## 文件与用途

| 目录 | 模型 | 文件 | 用途与结果 |
| --- | --- | --- | --- |
| `baseline/body/` | `Detector(False)`，body | `pet.pt`、`pet_weights.h`、`pet-q16.bin`、`network.json`、`metrics.json` | 首次正式 24 epoch 训练的身体框基线；PyTorch / Q9 权重与门控元数据。 |
| `baseline/head/` | `Detector(False)`，head | 同上 | 独立 head 预实验；从零训练，未用 ROI cache。 |
| `baseline/eye/` | `EyeNet`，24 通道 / 6 blocks | `pet_eye.pt`、`pet_eye_weights.h`、`pet_eye-q16.bin`、`network.json` | 初始双眼模型，以及级联眼模型微调的起点。 |
| `cascade/body/` | `Detector(False)`，微调 body | `pet.pt` | 从 `baseline/body/pet.pt` 微调 12 epoch；只保存了 PyTorch 权重。 |
| `cascade/head/` | `Detector(False)`，ROI head | `pet.pt` | 从零训练 32 epoch，输入是微调 body 的提议 ROI；只保存了 PyTorch 权重。 |
| `cascade/eye/` | `EyeNet`，24 通道 / 6 blocks | `pet_eye.pt`、`pet_eye_weights.h`、`pet_eye-q16.bin`、`network.json` | 最终稳健眼模型（16 epoch 浮点 + 4 epoch QAT）；包含导出的 Q9 权重。 |
| `s4_joint/` | `FineDetector`（17 层 S4 联合头+身，QAT） | `pet_fine.pt`、`pet_fine_weights.h`、`pet_fine-q16.bin`、`network.json`、`metrics.json` | 单次前向联合输出 96×64（stride 4）猫狗头部与 48×32（stride 8）全身（6,857 参数，复用机内 `bird_fixed_infer.h` 引擎，仅用 Oxford/Stanford Dogs/COCO/OpenImages V7 与跨域负样本，未用 FLW）；可用 `tools/pet_af/verify_s4.py tools/pet_af/weights/s4_joint --arm` 校验溢出与 Cortex-A7 逐位一致性。 |

`cascade/body/pet.pt`、`cascade/head/pet.pt` 是 `cascade_eval.py` 闭环评测实际使用的浮点权重。报告没有声称它们已经完成相机可用的 Q9 门控部署；目前带 `pet_weights.h` / `pet-q16.bin` 的导出件是上表明确列出的文件和早期基线。`network.json` 是原导出工具生成的网络结构/校验描述，`baseline/{body,head}/metrics.json` 是原评测报告，`cascade_eval.py` 会从后者读取初始链的 `gate_q9`；这些元数据均未改动。

没有提交 `pet_eye_float.pt`、训练中每轮覆盖的临时 checkpoint、`training.json`、cache、图片、数据集、DLL/LIB、日志或叠图。复现命令与指标见 [README](../README.md) 和 [离线试跑报告](../RESULTS.md)。

## 直接用于已训练模型的评测

以下命令从仓库根目录运行；`$datasets` 的布局见 [README](../README.md)，`$python` 需有 PyTorch、NumPy、OpenCV 等训练依赖。cache 和评测输出仍写入被 Git 忽略的 `artifacts/`，不会改写本目录的权重：

```powershell
$eval = 'artifacts/pet-af-cascade-v1/eval-from-weights'
& $python -B tools/pet_af/cascade_eval.py $datasets $eval `
  --old-body tools/pet_af/weights/baseline/body/pet.pt `
  --old-head tools/pet_af/weights/baseline/head/pet.pt `
  --old-eye  tools/pet_af/weights/baseline/eye/pet_eye.pt `
  --body     tools/pet_af/weights/cascade/body/pet.pt `
  --head     tools/pet_af/weights/cascade/head/pet.pt `
  --eye      "tuned_eye=tools/pet_af/weights/cascade/eye/pet_eye.pt"
& $python -B tools/pet_af/cascade_report.py $eval --dataset $datasets
```

若要重新导出权重而非使用随仓库提供的 Q9 文件，请先复制相应目录到 ignored 的 `artifacts/` 工作目录，再运行导出/回放命令，避免把 DLL、cache 或机器相关文件写进本目录。

## 校验

在仓库根目录执行即可核对所有文件未被换行转换或后续训练覆盖：

```powershell
$root = 'tools/pet_af/weights'
$manifest = Get-Content -Raw -Encoding UTF8 "$root/manifest.json" | ConvertFrom-Json
foreach ($entry in $manifest.files) {
    $file = Join-Path $root $entry.path
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLowerInvariant()
    if ((Get-Item -LiteralPath $file).Length -ne $entry.bytes -or $hash -ne $entry.sha256) {
        throw "Weight integrity check failed: $($entry.path)"
    }
}
```

## 许可与使用边界

仓库代码采用 MIT 许可；权重是训练产物，不是对训练数据或其标注的再授权。尤其 CatFLW / DogFLW 为 CC BY-NC 4.0，仅可用于非商业研究；其余数据集也各有条款（见 [数据来源表](../README.md#公开数据集来源与目录结构)）。在商业发布、再分发或机内集成前，需单独确认数据条款、权重许可和实际设备精度。本目录不包含 FLW 图片或原始数据。不要把这里的离线数值当成 Z 7II 的实测对焦精度。
