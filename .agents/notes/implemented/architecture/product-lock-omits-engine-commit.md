# 决策：引擎并入本仓后，产品锁不记引擎提交

Status: implemented

## 决策

引擎从 submodule 改为仓内目录 `engine/`，`product-lock.json` 不再有引擎条目。来源提交记在 [`engine/UPSTREAM.md`](../../../../engine/UPSTREAM.md)。

## 理由

产品锁不记引擎：引擎没有 gitlink，就没有可比对的东西。锁里写一个上游提交等于声称这棵树仍等于上游，第一个 Windows 专门化的改动落地时这句话就假了，而且没有任何 CI 能发现。

## 排除方案

在产品锁里继续记上游引擎提交：原因同上。

## 相关

现行的产品输入规则见 [`docs/development/product-release.md`](../../../../docs/development/product-release.md)。
