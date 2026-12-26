#include "TestSchemaIntuition.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace UlinCore;

namespace
{
QJsonObject simpleTool(const QString& name, bool dedicatedMetadata = false)
{
	QJsonObject properties{
		{ QStringLiteral("path"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} }
	};
	if (dedicatedMetadata) {
		properties.insert(QLatin1String(Protocol::kMetadataKey),
			QJsonObject{{ QStringLiteral("type"), QStringLiteral("object") }});
	}
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("function") },
		{ QStringLiteral("function"), QJsonObject{
			{ QStringLiteral("name"), name },
			{ QStringLiteral("description"), QStringLiteral("Business tool ") + name },
			{ QStringLiteral("parameters"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("properties"), properties }
			} }
		} }
	};
}

QJsonArray simpleTools(std::initializer_list<const char*> names)
{
	QJsonArray result;
	for (const char* name : names)
		result.append(simpleTool(QString::fromLatin1(name)));
	return result;
}

QJsonObject readJsonObject(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return {};
	return QJsonDocument::fromJson(file.readAll()).object();
}

class SchemaIntuitionCaptureModel final : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;

	QString name() const override { return QStringLiteral("schema-intuition-capture"); }
	void start(const ModelRequest& request, const ModelCallbacks&) override { requests.append(request); }
	void cancel() override {}
};
}

void TestSchemaIntuition::refreshAlternatesAndWritesSeparateMarkFile()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("schema-intuition.json"));
	Intuition::UlinCoreSchemaIntuition intuition(path);
	QString error;
	QVERIFY2(intuition.refresh(simpleTools({ "alpha", "beta", "gamma", "delta" }), {}, &error),
		qPrintable(error));

	const auto& marks = intuition.marks();
	QCOMPARE(marks.size(), 4);
	QVERIFY(marks.value(QStringLiteral("alpha")).fullMetadata);
	QVERIFY(!marks.value(QStringLiteral("beta")).fullMetadata);
	QVERIFY(marks.value(QStringLiteral("gamma")).fullMetadata);
	QVERIFY(!marks.value(QStringLiteral("delta")).fullMetadata);
	QCOMPARE(marks.value(QStringLiteral("beta")).metadataReference,
		Protocol::wireName(QStringLiteral("alpha")));
	QCOMPARE(marks.value(QStringLiteral("delta")).metadataReference,
		Protocol::wireName(QStringLiteral("gamma")));
	for (const auto& mark : marks)
		QVERIFY(mark.expose);

	const QJsonObject document = readJsonObject(path);
	QCOMPARE(document.value(QStringLiteral("version")).toInt(), 1);
	const QJsonObject stored = document.value(QStringLiteral("marks")).toObject();
	QCOMPARE(stored.size(), 4);
	QCOMPARE(stored.value(QStringLiteral("beta")).toObject().value(QStringLiteral("fullMetadata")).toBool(true), false);

	Intuition::SchemaIntuitionConfig l0;
	l0.level = Intuition::SchemaIntuitionLevel::L0Full;
	QVERIFY(intuition.refresh(simpleTools({ "alpha", "beta" }), l0, &error));
	QVERIFY(intuition.marks().value(QStringLiteral("beta")).fullMetadata);
	QCOMPARE(intuition.marks().size(), 2);
}

void TestSchemaIntuition::loadRestoresMarksByIntentName()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("schema-intuition.json"));
	QFile file(path);
	QVERIFY(file.open(QIODevice::WriteOnly));
	const QJsonObject document{
		{ QStringLiteral("version"), 1 },
		{ QStringLiteral("marks"), QJsonObject{
			{ QStringLiteral("alpha"), QJsonObject{
				{ QStringLiteral("expose"), false },
				{ QStringLiteral("fullMetadata"), true }
			} },
			{ QStringLiteral("beta"), QJsonObject{
				{ QStringLiteral("expose"), true },
				{ QStringLiteral("fullMetadata"), true }
			} },
			{ QStringLiteral("gamma"), QJsonObject{
				{ QStringLiteral("expose"), true },
				{ QStringLiteral("fullMetadata"), false },
				{ QStringLiteral("metadataReference"), QStringLiteral("beta") }
			} }
		} }
	};
	QCOMPARE(file.write(QJsonDocument(document).toJson()), qint64(QJsonDocument(document).toJson().size()));
	file.close();

	Intuition::UlinCoreSchemaIntuition intuition(path);
	QString error;
	QVERIFY2(intuition.load(&error), qPrintable(error));
	QCOMPARE(intuition.marks().size(), 3);
	QVERIFY(!intuition.marks().value(QStringLiteral("alpha")).expose);
	QVERIFY(!intuition.marks().value(QStringLiteral("gamma")).fullMetadata);
	QCOMPARE(intuition.marks().value(QStringLiteral("gamma")).metadataReference, QStringLiteral("beta"));
}

void TestSchemaIntuition::protocolFollowsExposeAndSchemaMarks()
{
	const QJsonArray tools = simpleTools({ "alpha", "beta", "gamma" });
	Intuition::SchemaIntuitionMarks marks;
	Intuition::SchemaIntuitionMark alpha;
	alpha.expose = false;
	marks.insert(QStringLiteral("alpha"), alpha);
	Intuition::SchemaIntuitionMark beta;
	marks.insert(QStringLiteral("beta"), beta);
	Intuition::SchemaIntuitionMark gamma;
	gamma.fullMetadata = false;
	gamma.metadataReference = QStringLiteral("beta");
	marks.insert(QStringLiteral("gamma"), gamma);

	const QJsonArray encoded = Protocol::encodeToolSchemas(tools, true, marks);
	QStringList names;
	for (const QJsonValue& value : encoded)
		names.append(value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString());
	QCOMPARE(names, QStringList({ QStringLiteral("beta"), QStringLiteral("gamma") }));
	const QJsonObject gammaFn = encoded.at(1).toObject().value(QStringLiteral("function")).toObject();
	const QJsonObject gammaMeta = gammaFn.value(QStringLiteral("parameters")).toObject()
		.value(QStringLiteral("properties")).toObject().value(QLatin1String(Protocol::kMetadataKey)).toObject();
	QVERIFY(gammaMeta.value(QStringLiteral("description")).toString().contains(QStringLiteral("beta")));
}

void TestSchemaIntuition::kernelPersistsMarksWithoutChangingIntent()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	auto model = std::make_shared<SchemaIntuitionCaptureModel>();
	UlinCoreKernel kernel;
	kernel.setModel(model);
	kernel.setIntentsPath(dir.filePath(QStringLiteral("intents.json")));
	kernel.setSchemaIntuitionPath(dir.filePath(QStringLiteral("schema-intuition.json")));
	kernel.run(QStringLiteral("hello"));
	QTRY_COMPARE(model->requests.size(), 1);
	const ModelRequest request = model->requests.first();
	kernel.cancel();

	QVERIFY(request.tools.size() > 2);
	QVERIFY(!request.schemaIntuition.isEmpty());
	int full = 0;
	int simplified = 0;
	for (const QJsonValue& value : request.tools) {
		const QString name = value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		if (!request.schemaIntuition.contains(name))
			continue;
		if (request.schemaIntuition.value(name).fullMetadata)
			++full;
		else
			++simplified;
	}
	QVERIFY(full > 0);
	QVERIFY(simplified > 0);
	for (const Intent& intent : kernel.intents().all())
		QVERIFY(!intent.toJson().contains(QStringLiteral("schemaIntuition")));
	QFile markFile(dir.filePath(QStringLiteral("schema-intuition.json")));
	QVERIFY(markFile.exists());
	QVERIFY(!markFile.fileName().endsWith(QStringLiteral("intents.json")));
}
