# 决策：窗口状态归各自的窗口，不放公用头文件

Status: implemented

## 决策

- 四个小窗口句柄收成 `host_windows`，句柄是原子量：任务线程和管道线程也在读。
- 工具栏的激活、全屏隐藏、摆放、自动隐藏和前台窗口状态归 `ime_windows_toolbar.cpp` 的控制器；别的文件经 `IsImeActive`、`SetImeActive` 访问。
- 实测内容尺寸和上次的阴影边距归 `FloatingToolbarPresenter`：量尺寸的是它，工具栏布局向它要。
- 候选窗定位状态归 `ime_windows_candidate.cpp`，状态提示是否在屏上归 `caret_state_indicator.cpp`。

## 理由

公用头文件里的可变全局谁都能写，改一处布局或显隐要翻好几个文件才知道谁在改。

## 排除方案

- 把工具栏两处尺寸计算合成一处：取整次序和半屏上限用的缩放不同，合并就要选一种，会改像素结果，没有做。
