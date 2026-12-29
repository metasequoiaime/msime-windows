# 决策：不随包分发首右 Plus 与拼音加加辅助码表

Status: implemented

## 决策

内置辅助码去掉首右 Plus（`shouyouplus`）和拼音加加（`jiajia`）。配置里的旧名字按未知方案处理：按蓝天小雨点生效，原值不改写。双拼键位方案「拼音加加」（`pinyinjiajia`）与码表无关，保留。

## 理由

- 首右 Plus：[方案作者仓库](https://github.com/shoudaoshuangpin/shoudaoshouyouplus)的 `LICENSE` 写明未经书面许可不得再分发、打包到其它软件或修改。
- 拼音加加辅助码：一部分条目取自商业软件安装包内的数据表。

## 排除方案

- 保留文件、只从设置页隐藏：文件仍随安装包分发。
- 为旧名字单独做「无辅助码」分支：与其它未知方案的处理不一致。

## 怎么套用

新增内置码表前先确认有再分发许可。用户仍可把自己的码表放进 `helpcodes\custom`。
