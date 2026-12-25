# 决策：全拼切分平局时取较短的首音节

Status: implemented

## 决策

两种切分的音节数相同时，选首音节较短的那个（`engine/quanpin/quanpin_utils.cpp` 的 `cut_one_piece_min_segments`）。

## 理由

在 48068 条带词典切分的多音节词上量过，翻成前向最长匹配会从 99.605% 掉到 99.393%：拼音的 `n` / `ng` 歧义让前向最长匹配在中文上不成立。

## 排除方案

前向最长匹配：原因同上。

## 怎么套用

歧义切分交给词典和整句打分裁决，见 [`engine/AGENTS.md`〈切分与候选〉](../../../../engine/AGENTS.md#切分与候选)。不要为个别词改平局判据。
