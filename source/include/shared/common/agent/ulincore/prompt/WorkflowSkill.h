#pragma once

#include <QString>

namespace UlinCore
{
// 内置 workflow skill 的文件释放与 Prompt 包装，统一由 prompt 层负责。
// 目标文件已存在时不覆盖（用户可就地改），不存在时从 qrc 释放一份可写副本。
QString loadOrReleaseSkill(const QString& skillDir, const QString& fileName, const QString& resourcePath);

// Chat 使用轻量 core skill；生成（及 SkillAuthoring）使用完整 skill。
QString selectWorkflowSkill(const QString& fullSkill, const QString& coreSkill, bool generation);

// 只精简注入模型的副本：去掉 front matter，压缩 JSON 示例里的空白，
// 保留额外的自定义头字段、非 JSON 示例和原始换行；外层包 workflow_skill 标签。
QString workflowSkillBlock(const QString& skill);
}
