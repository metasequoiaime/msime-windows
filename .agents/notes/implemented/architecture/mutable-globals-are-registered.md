# 决策：文件级可变全局逐个登记，全仓检查

Status: implemented

## 决策

能消除的全局改成参数、返回值或对象成员。消不掉的允许存在也允许新增，条件是在 `scripts/ci/structure_checks/globals.toml` 登记是什么、归谁、谁能写、为什么消不掉。`server/src`、`windows/src`、`engine`、`ui` 都查；本身不变的声明为 `const` 或 `constexpr`，不进登记表。

## 理由

有些全局确实必要，只许减少、不许增加的规定会逼人把状态藏进函数内 `static` 或单例访问函数，数字好看了，信息更隐蔽。要的是信息集中、让修改方知道有这样一个东西。

## 怎么套用

待消除（`remove`）只用于准备收成对象或消掉的存量，个数只许减少。已经有锁、只在一个文件里可见的工作线程状态写 `keep`：收成结构体不改变信息归属。

## 相关

检查认得与认不得的写法见 [`scripts/ci/structure_checks/README.md`](../../../../scripts/ci/structure_checks/README.md)。
