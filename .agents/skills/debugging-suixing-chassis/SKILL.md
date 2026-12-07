---
name: debugging-suixing-chassis
description: Use when selecting, wiring, or bench-testing the Suixing V4 chassis with Phytium Pi V3 and STM32C532, including KIT0085 or DFR0601 compatibility, adjustable current limits, encoder faults, COIN-D6 or stereo dropouts, and motion-link timeouts.
---

# 排查随行底盘联调问题

适用于随行 V4 两驱底盘的采购核对、架空台架和装车前联调。按供电、执行、感知和通信定位问题。结论注明证据来自原厂规格、供货方答复、合成回放或实物测量。

## 按表现找入口

| 表现 | 先看 |
|---|---|
| 套件是否含驱动，支架或轮径是否匹配，固定 12 V 电源是否够用 | [采购与动力台架](references/power-and-drive.md) |
| 电机不转、方向反了、编码器不计数或每圈计数不符 | [逐路上电验证](references/power-and-drive.md#逐路上电验证) |
| 电机启动时飞腾派重启、双目掉线，或雷达没有串口数据 | [传感器取流与供电排查](references/perception-and-control.md#传感器取流与供电排查) |
| RPMsg 回环通过但 STM32 不执行，或双传感器并跑延迟升高 | [控制链与并发验证](references/perception-and-control.md#控制链与并发验证) |

## 开始排查

1. 记录实际 SKU、铭牌或硬件版本、固件与镜像、接线和首个症状。采购评估先核对套装内容、器件电气额定值、逻辑电平与安装基准。接入前核对接口丝印和实物接头。
2. 按单设备、单轮、双轮、传感器并发、业务控制链逐层复验。故障出现后恢复到最近通过的组合，单次只变更一项，保留修正前后的对照。
3. 复用[开发与验收基线](../../../docs/开发与验收基线.md)和 [V4 概念装配](../../../docs/rover-v1-20261116/cad-v4-two-drive/README.md)。交接记录写明故障影响、判定依据、修正项、验收结果和待实测项，并保存对应波形、日志或测量记录。

## 注意事项

- 台架先固定底盘、架空车轮，确认硬件断电可用，再允许电机输出。拆接线前关输出，故障测试先在无人台架上做。
- 分别确认电机动力、控制逻辑及编码器供电。按信号接口确认电平和地参考。装车后复测动力起步时计算支路的稳定性。
