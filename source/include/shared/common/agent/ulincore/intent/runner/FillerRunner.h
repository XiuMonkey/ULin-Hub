#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace UlinCore
{
class UlinCoreKernel;

// 跨线程的 filler 适配：worker 线程需要填值时，阻塞切回 Kernel 线程。
class UlinCoreFillerRunner
{
public:
	explicit UlinCoreFillerRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}

	bool fill(int generation, const QJsonObject& request, const QJsonObject& context,
		QJsonValue* value, QString* error);

private:
	UlinCoreKernel* m_kernel = nullptr;
};
} // namespace UlinCore
