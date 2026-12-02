#pragma once

namespace UlinCore::PromptContract
{
// 协议与提示词共享的字段名/阶段/模式，避免两边各写一套。
inline constexpr char kMetadataKey[] = "__ulincore_meta";
inline constexpr char kCaller[] = "caller";
inline constexpr char kTags[] = "tags";
inline constexpr char kIntent[] = "Intent";
inline constexpr char kDefConst[] = "defConst";
inline constexpr char kDefVar[] = "defVar";
inline constexpr char kGenerationMode[] = "generationMode";

inline constexpr char kSnapshot[] = "snapshot";
inline constexpr char kRuleDependent[] = "ruleDependent";
inline constexpr char kAgentDependent[] = "agentDependent";

enum class Phase
{
	Chat,
	Generation,
	Authoring,
	SkillAuthoring
};
} // namespace UlinCore::PromptContract
