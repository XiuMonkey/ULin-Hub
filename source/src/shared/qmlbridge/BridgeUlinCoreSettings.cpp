#include "qmlbridge/BridgeUlinCoreSettings.h"

UlinCoreSettingsBridge::UlinCoreSettingsBridge(QObject* parent)
	: QObject(parent)
	, m_models(new UlinCore::UlinCoreModelSettings(this))
{
	connect(&UlinCore::UlinCoreSettings::instance(), &UlinCore::UlinCoreSettings::changed, this, &UlinCoreSettingsBridge::changed);
	connect(m_models, &UlinCore::UlinCoreModelSettings::rowsChanged, this, [this]() {
		emit providersChanged();
		emit modelsChanged();
		});
	connect(m_models, &UlinCore::UlinCoreModelSettings::statusChanged, this, &UlinCoreSettingsBridge::statusChanged);
	connect(m_models, &UlinCore::UlinCoreModelSettings::busyChanged, this, &UlinCoreSettingsBridge::busyChanged);
	connect(m_models, &UlinCore::UlinCoreModelSettings::formFeedbackChanged, this, &UlinCoreSettingsBridge::formFeedbackChanged);
	connect(m_models, &UlinCore::UlinCoreModelSettings::statusTextChanged, this, &UlinCoreSettingsBridge::statusTextChanged);
}
