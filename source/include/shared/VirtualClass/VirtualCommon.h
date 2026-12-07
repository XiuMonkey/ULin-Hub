#pragma once

// 兼容伞头：旧代码仍可 include 本头；新代码按需包含 VirtualClass/ 下的具体接口头。
// 接口：Theme、Main、ConnectionManager、Translation、UiHost、BlockBackendHost、HostServices。

#include "VirtualClass/VirtualTheme.h"
#include "VirtualClass/VirtualMain.h"
#include "VirtualClass/VirtualConnectionManager.h"
#include "VirtualClass/VirtualTranslation.h"
#include "VirtualClass/VirtualUiHost.h"
#include "VirtualClass/VirtualBlockBackendHost.h"
#include "VirtualClass/VirtualHostServices.h"
