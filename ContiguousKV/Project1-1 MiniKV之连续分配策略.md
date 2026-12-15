# Project1-1 MiniKV之连续分配策略

## 题目描述
编写一个 KV Cache 管理器，支持多个 Request。每个活跃 Request 有唯一 ID、当前 Token 总数及按 Token 顺序排列的 Block 链表。一个 Request 有 T 个 Token 时，占用 ceil(T/S) 个 Block；除最后一个 Block 外，其余 Block 均已存满。空闲 Block 的 Request ID 为空字符串。

公开依赖 MiniKV.h 定义了纯虚类 MiniKV，要求实现以下六项操作。具体策略类的头文件给出了函数签名与需要管理的数组、链表和哈希表。虚函数固定对外接口，物理 Block 用数组管理，请求的逻辑 Block 顺序用自行维护的链表管理，通过自行实现的哈希表按 Request ID 查找。

| 函数 | 功能 |
| --- | ---|
|allocate(id, tokenCount)|新建 Request 并分配所需 Block|
|append(id, newTokenCount)|为现有 Request 增加 Token|
|lookup(id)|通过自行实现的哈希表查找 Request；返回只读指针，不存在时返回 nullptr|
|free(id)|删除 Request 并释放全部 Block|
|displayMemory()|按物理编号输出所有 Block 的归属|
|displayRequest(id)|输出一个 Request 的 Token 数与逻辑 Block 顺序|

allocate 在 ID 已存在、tokenCount <= 0 或无法获得所需空间时返回 false。append 在 ID 不存在、newTokenCount <= 0 或空间不足时返回 false。free 在 ID 不存在时返回 false。成功释放的 ID 可重新使用。任何失败操作都必须保持原状态，不能先填入一部分 Token、占用一部分 Block 后再返回失败。

append 应先计算原最后一个 Block 的剩余容量；只有超出该容量时才申请新 Block。若需要的新 Block 不能全部获得，即使原最后一个 Block 还有剩余位置，本次追加也应整体失败。

displayMemory() 依次输出 N 项，项间以一个空格隔开；占用项输出 Request ID，空闲项输出 -。

displayRequest(id) 在 ID 不存在时输出 NOT FOUND；存在时输出 tokenCount blockCount blockID...，Block 编号按逻辑链表顺序排列。两个函数均不输出末尾换行，由提供的 main.cpp 输出换行。

lookup 注意查找时必须比较完整 ID，不能仅比较哈希值，因为存在哈希冲突的可能；哈希函数可自行选择，冲突采用链地址法处理。

不得用 vector、list、deque、map、unordered_map、set 等标准容器代替指定的数据结构；可以使用 std::string。正确释放所有动态分配的内存。函数和成员声明以公开头文件为准。

## 连续分配规则
allocate 选取**起点编号最小**、长度足够的连续空闲区间。append 需要新 Block 时，**只尝试原区间右侧紧邻的 Block**；如果右侧所需 Block 未全部空闲，或者超出物理内存边界，直接返回 false。本题不搬迁已有请求。即使物理内存的其他位置有足够多的空闲 Block，也不能用它们替代右侧相邻位置。

*为了方便大家在自己的IDE上进行实验，我们这次将所有的代码都开放给大家了，包括数据生成的代码，在gen.cpp中（注意去掉注释后才可以用），有需要的同学可以使用这个帮助实验测试，当然也可以自行按照上述的输入格式来构造*

## 输入格式
第一行输入 N S Q，分别表示 Block 总数、每个 Block 容量和命令数；随后 Q 行，每行是一条命令。命令和对应的函数关系如下：

|输入命令|调用的函数|输出|
|---|---|---|
|ALLOC id count|allocate(id,count)|OK 或 FAIL|
|APPEND id count|append(id,count)|OK 或 FAIL|
|FREE id|free(id)|OK 或 FAIL|
|LOOKUP id|lookup(id)|FOUND tokenCount blockCount 或 NOT FOUND|
|REQUEST id|displayRequest(id)|Request 状态或 NOT FOUND|
|MEMORY|displayMemory()|每个物理 Block 的归属|

*tips: tokenCount 表示该request所占用的token总数，blockCount表示该request占用的block总数*

## 输出格式
每条命令产生一行输出。返回布尔值的操作由主程序输出 OK 或 FAIL。

## 数据范围
- 1 <= N <= 2000，1 <= S <= 100000，1 <= Q <= 3000。
- Request ID 长度为 1 至 32，只含英文字母与数字。
- count 范围为 0 至 1000000，其中 0 用于测试失败操作。
- 有效请求的 Token 数之和不超过 INT_MAX。

### 样例输入

```
8 4 15
ALLOC A 8
ALLOC B 8
LOOKUP A
APPEND A 1
REQUEST A
MEMORY
FREE B
APPEND A 1
REQUEST A
MEMORY
FREE A
LOOKUP A
LOOKUP B
ALLOC C 12
MEMORY
```
​
### 样例输出

```
OK
OK
FOUND 8 2
FAIL
8 2 0 1
A A B B - - - -
OK
OK
9 3 0 1 2
A A A - - - - -
OK
NOT FOUND
NOT FOUND
OK
C C C - - - - -
```
​
### 样例说明
样例中 A 的右侧被 B 占用，因此 A 需要增加 Block 时，即使后面仍有空闲 Block，连续策略也返回失败。输出中的 REQUEST 表示 Request 的 Token 数、Block 数和逻辑 Block 编号；MEMORY 表示从 Block 0 开始的物理归属。