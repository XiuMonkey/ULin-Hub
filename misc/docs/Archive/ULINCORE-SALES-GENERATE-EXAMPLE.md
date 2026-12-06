# 生成示例：销售报告

这次不使用本地文档审计，改用一份销售 CSV。模型没有先验答案，必须实际读取文件。

数据文件：

```text
misc/docs/Template/ULINCORE-SALES-DATA.csv
```

## 生成调用

```text
/it eng.sales.report {"path":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/ULINCORE-SALES-DATA.csv","region":"East","topN":3} -> {
  "caller": "user",
  "generationMode": {
    "allowBareLiterals": false,
    "requireVariableDescription": true
  },
  "tags": ["save"],
  "prompt": [
    "读取 ",
    { "$ref": "inputs.path" },
    " 的销售 CSV。只分析区域 ",
    { "$ref": "inputs.region" },
    "，按销售额排序，生成一份包含总收入、前 ",
    { "$ref": "inputs.topN" },
    " 个产品和简短结论的销售报告。不要修改文件。"
  ]
}
```

这里没有 `outputTemplate`，也没有把任何报告正文写进 prompt。

## 期望行为

模型应该：

1. 调用 `read_file` 读取 CSV
2. 用 `$ref inputs.path`，不能写死路径
3. 对读取结果建立变量
4. 把筛选、排序、汇总、结论作为随 region/path/topN 变化的变量或步骤结果
5. 自己调用 `output`
6. 不把当前这份 CSV 的结论写成静态 defConst

## 生成后执行

```text
/it eng.sales.report {"path":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/ULINCORE-SALES-DATA.csv","region":"East","topN":3}
```

再用不同区域和 topN：

```text
/it eng.sales.report {"path":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/ULINCORE-SALES-DATA.csv","region":"West","topN":2}
```

如果换区域后报告内容完全不变，说明结论还是静态常量。

## 重点观察

```text
1. 有没有真的 read_file
2. 有没有输入绑定
3. 有没有把“结论/报告”定义为变量
4. output 是否引用变量或步骤结果
5. 有没有把 CSV 结论预写成常量
6. 有没有未定义变量
7. 有没有重复 stepId
8. 有没有只思考、不读文件
```

## 为什么换这个例子

旧例子是本地文档审计，模型之前已经看过文档，容易凭借上下文或预写文本“猜”出结论。

销售 CSV 是新的数据，且可以通过改 region/topN 直接观察结果是否真的随参数变化。
