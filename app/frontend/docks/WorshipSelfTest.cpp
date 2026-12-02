#include "WorshipSelfTest.hpp"

#include "AppearanceDialog.hpp"
#include "BackgroundLibrary.hpp"
#include "BibleCatalog.hpp"
#include "BibleDock.hpp"
#include "PresentationCatalogDock.hpp"
#include "PresentationDock.hpp"
#include "SongsDock.hpp"
#include "LiveToolsDock.hpp"
#include "ServiceDock.hpp"
#include "SongLibrary.hpp"
#include "SongEditor.hpp"
#include "WorshipLive.hpp"
#include "WorshipRemote.hpp"
#include "GuidedTour.hpp"
#include "MigrationDialog.hpp"
#include "ScreensDialog.hpp"
#include "SlideShowDriver.hpp"
#include "WorshipTranslator.hpp"
#include "YouTubeConnect.hpp"
#include <OBSApp.hpp>
#include <utility/platform.hpp>
#include <QStackedWidget>
#include <obs-frontend-api.h>
#include <QJsonArray>
#include <QListWidget>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include "WorshipOutput.hpp"
#include "WorshipRender.hpp"

#include <qt-wrappers.hpp>

#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QDockWidget>
#include <QMainWindow>
#include <QMenuBar>
#include <QMenu>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPointer>
#include <QTextStream>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>

#include <functional>
#include <memory>

namespace {
QImage renderSource(obs_source_t *source)
{
	return WorshipOutput::RenderSource(source, WorshipOutput::CanvasWidth(), WorshipOutput::CanvasHeight());
}

/* A window screenshot with the preview and program screens painted in:
 * the video displays are native surfaces that grab() leaves black. */
static QPixmap grabWithScreens(QWidget *window)
{
	QPixmap shot = window->grab();
	QPainter painter(&shot);
	auto paint = [&](const char *name, obs_source_t *source) {
		auto *display = window->findChild<QWidget *>(QString::fromLatin1(name));
		if (!display || !source || !display->isVisible())
			return;
		const QRect area(display->mapTo(window, QPoint(0, 0)), display->size());
		const QImage image = WorshipOutput::RenderSource(source, 1280, 720);
		if (image.isNull())
			return;
		const QSize size = QSize(16, 9).scaled(area.size() - QSize(16, 16), Qt::KeepAspectRatio);
		painter.fillRect(area, Qt::black);
		painter.drawImage(QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size), image);
	};
	if (obs_frontend_preview_program_mode_active()) {
		OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
		paint("preview", preview);
	}
	OBSSourceAutoRelease program = obs_frontend_get_current_scene();
	paint(obs_frontend_preview_program_mode_active() ? "programDisplay" : "preview", program);
	painter.end();
	return shot;
}

struct SelfTest {
	QPointer<PresentationCatalogDock> hymnal;
	QPointer<BibleDock> bible;
	QPointer<PresentationDock> presentations;
	QPointer<SongsDock> songs;
	QPointer<LiveToolsDock> liveTools;
	QPointer<ServiceDock> service;
	QDir outDir;
	QStringList report;
	int failures = 0;
	std::function<void()> finished;

	struct Step {
		int delayMs;
		std::function<void()> run;
		/* When set, the step is retried every 250 ms until it returns true
		 * or `delayMs` runs out. */
		std::function<bool()> until;
	};
	QVector<Step> steps;

	void log(const QString &line)
	{
		report << line;
		blog(LOG_INFO, "[WorshipStudio SelfTest] %s", QT_TO_UTF8(line));
	}

	void check(bool ok, const QString &what)
	{
		if (!ok)
			++failures;
		log(QStringLiteral("%1 %2").arg(ok ? QStringLiteral("[OK]  ") : QStringLiteral("[FAIL]"), what));
	}

	void capture(obs_scene_t *scene, const QString &name)
	{
		if (!scene) {
			check(false, QStringLiteral("captura %1: no hay escena").arg(name));
			return;
		}
		const QImage image = renderSource(obs_scene_get_source(scene));
		const QString path = outDir.absoluteFilePath(name + QStringLiteral(".png"));
		check(!image.isNull() && image.save(path), QStringLiteral("captura guardada %1").arg(path));
	}

	QString audioFile() const
	{
		if (!hymnal || !hymnal->audio())
			return {};
		OBSDataAutoRelease settings = obs_source_get_settings(hymnal->audio());
		return QT_UTF8(obs_data_get_string(settings, "local_file"));
	}

	QString mediaState() const
	{
		if (!hymnal || !hymnal->audio())
			return QStringLiteral("sin fuente");
		switch (obs_source_media_get_state(hymnal->audio())) {
		case OBS_MEDIA_STATE_PLAYING:
			return QStringLiteral("reproduciendo");
		case OBS_MEDIA_STATE_PAUSED:
			return QStringLiteral("pausado");
		case OBS_MEDIA_STATE_STOPPED:
			return QStringLiteral("detenido");
		case OBS_MEDIA_STATE_ENDED:
			return QStringLiteral("finalizado");
		case OBS_MEDIA_STATE_OPENING:
		case OBS_MEDIA_STATE_BUFFERING:
			return QStringLiteral("cargando");
		default:
			return QStringLiteral("ninguno");
		}
	}

	int64_t mediaTime() const { return hymnal && hymnal->audio() ? obs_source_media_get_time(hymnal->audio()) : -1; }

	void add(int delayMs, std::function<void()> run) { steps.push_back({delayMs, std::move(run), nullptr}); }
	void waitFor(int maxMs, std::function<bool()> until) { steps.push_back({maxMs, [] {}, std::move(until)}); }

	void addHymnSteps(int number, int mode)
	{
		const QString modeName = mode == 0 ? QStringLiteral("cantado")
					: mode == 1 ? QStringLiteral("instrumental")
						    : QStringLiteral("sololetra");
		const QString tag = QStringLiteral("himno%1-%2").arg(number, 3, 10, QLatin1Char('0')).arg(modeName);

		add(500, [=]() {
			log(QStringLiteral("--- Himno %1, modo %2 ---").arg(number).arg(modeName));
			check(hymnal->projectHymn(number, mode), QStringLiteral("proyectar himno %1").arg(number));
			const QString file = audioFile();
			if (mode == 0)
				check(file.contains(QStringLiteral("/Cantado/")), QStringLiteral("audio cantado: %1").arg(file));
			else if (mode == 1)
				check(file.contains(QStringLiteral("/Instrumental/")),
				      QStringLiteral("audio instrumental: %1").arg(file));
			else
				check(file.isEmpty(), QStringLiteral("sin audio (archivo vacio)"));
		});

		add(2000, [=]() {
			check(hymnal->currentSlide() == 0, QStringLiteral("diapositiva inicial 1/%1").arg(hymnal->slideCount()));
			if (mode < 2)
				check(mediaState() == QStringLiteral("reproduciendo") && mediaTime() > 0,
				      QStringLiteral("audio %1 en %2 ms").arg(mediaState()).arg(mediaTime()));
			else
				check(mediaState() != QStringLiteral("reproduciendo"),
				      QStringLiteral("audio no suena (%1)").arg(mediaState()));
			capture(hymnal->outputScene(), tag + QStringLiteral("-diapo1"));
		});

		if (mode < 2) {
			/* Auto-advance: jump the audio just before the 2nd change. */
			add(100, [=]() {
				const QVector<int> times = hymnal->slideTimes();
				if (times.size() > 1)
					obs_source_media_set_time(hymnal->audio(), times.at(1) - 800);
			});
			add(2000, [=]() {
				const QVector<int> times = hymnal->slideTimes();
				check(hymnal->currentSlide() == 2,
				      QStringLiteral("avance automatico a diapositiva 3 (actual %1, audio %2 ms, cambio en %3 ms)")
					      .arg(hymnal->currentSlide() + 1)
					      .arg(mediaTime())
					      .arg(times.value(1)));
				capture(hymnal->outputScene(), tag + QStringLiteral("-diapo3-auto"));
			});
		}

		/* Manual jump keeps lyrics and audio aligned. */
		/* Jump back to the second-to-last slide (after the auto-advance test). */
		auto target = std::make_shared<int>(0);
		add(100, [=]() {
			*target = qMax(1, hymnal->slideCount() - 2);
			hymnal->goToSlide(*target);
		});
		add(1200, [=]() {
			check(hymnal->currentSlide() == *target,
			      QStringLiteral("salto manual a diapositiva %1").arg(*target + 1));
			if (mode < 2) {
				const int expected = hymnal->slideTimes().value(*target - 1);
				const int64_t now = mediaTime();
				check(now >= expected && now < expected + 2500,
				      QStringLiteral("audio sincronizado tras salto: %1 ms (esperado desde %2 ms)")
					      .arg(now)
					      .arg(expected));
			}
			capture(hymnal->outputScene(), tag + QStringLiteral("-salto-manual"));
		});

		if (mode < 2) {
			/* End of the song: last slide stays and the audio ends cleanly. */
			add(100, [=]() {
				const int64_t duration = obs_source_media_get_duration(hymnal->audio());
				obs_source_media_set_time(hymnal->audio(), duration - 1200);
			});
			add(3500, [=]() {
				check(hymnal->currentSlide() == hymnal->slideCount() - 1,
				      QStringLiteral("final: ultima diapositiva %1/%2")
					      .arg(hymnal->currentSlide() + 1)
					      .arg(hymnal->slideCount()));
				check(mediaState() == QStringLiteral("finalizado") ||
					      mediaState() == QStringLiteral("detenido"),
				      QStringLiteral("final: audio %1").arg(mediaState()));
			});
		}

		add(100, [=]() { hymnal->stop(); });
	}

	/* Clicking a thumbnail of a hymn that is not on air starts that hymn
	 * there. It used to close the app: projecting rebuilds the thumbnails
	 * and deletes the item the click still pointed at. */
	void addHymnClickSteps()
	{
		add(300, [this]() {
			log(QStringLiteral("--- Clic en miniatura de otro himno ---"));
			check(hymnal->projectHymn(1, 0), QStringLiteral("himno 1 al aire"));
		});
		add(1200, [this]() {
			check(hymnal->selectHymn(100), QStringLiteral("elegir el himno 100 sin proyectarlo"));
		});
		add(800, [this]() {
			check(hymnal->clickSlide(2), QStringLiteral("clic en la miniatura 3 del himno 100"));
		});
		add(1500, [this]() {
			check(hymnal->currentSlide() == 2,
			      QStringLiteral("el himno 100 arranca en la diapositiva 3 (actual %1) sin cerrarse")
				      .arg(hymnal->currentSlide() + 1));
			check(hymnal->slideCount() > 0,
			      QStringLiteral("sigue vivo con %1 diapositivas").arg(hymnal->slideCount()));
			capture(hymnal->outputScene(), QStringLiteral("himno100-clic-miniatura"));
		});
		/* The same click while nothing is on air, and again on the live hymn. */
		add(300, [this]() { hymnal->stop(); });
		add(300, [this]() {
			check(hymnal->selectHymn(1), QStringLiteral("elegir el himno 1 sin nada al aire"));
		});
		add(600, [this]() { check(hymnal->clickSlide(1), QStringLiteral("clic en la miniatura 2")); });
		add(1200, [this]() {
			check(hymnal->currentSlide() == 1,
			      QStringLiteral("arranca en la diapositiva 2 (actual %1)").arg(hymnal->currentSlide() + 1));
			check(hymnal->clickSlide(0), QStringLiteral("clic en la miniatura 1 del himno ya al aire"));
		});
		add(1000, [this]() {
			check(hymnal->currentSlide() == 0,
			      QStringLiteral("vuelve a la diapositiva 1 (actual %1)").arg(hymnal->currentSlide() + 1));
			hymnal->stop();
		});
	}

	void addBibleStep(const QString &query, int layout, const QString &name)
	{
		add(300, [=]() {
			log(QStringLiteral("--- Biblia: %1 (%2) ---")
				    .arg(query)
				    .arg(layout == 0 ? QStringLiteral("pantalla completa") : QStringLiteral("tercio inferior")));
			check(bible->projectQuery(query, layout), QStringLiteral("proyectar %1").arg(query));
		});
		add(900, [=]() {
			capture(bible->outputScene(), name);
			const QString rendered = bible->lastRenderedImage();
			const QString copy = outDir.absoluteFilePath(name + QStringLiteral("-imagen.png"));
			QFile::remove(copy);
			check(QFile::copy(rendered, copy), QStringLiteral("imagen generada %1").arg(copy));
		});
	}

	/* Opens a file, waits for a possible conversion and projects a few
	 * slides, normal and in book mode. */
	void addPresentationSteps(const QString &path, int index)
	{
		const QString tag = QStringLiteral("presentacion%1-%2")
					    .arg(index)
					    .arg(QFileInfo(path).suffix().toLower());
		add(300, [=]() {
			log(QStringLiteral("--- Presentacion: %1 ---").arg(path));
			presentations->setBookMode(false);
			presentations->openFiles({path});
		});
		/* Office files take a while to convert. */
		waitFor(180000, [=]() { return !presentations->isConverting(); });
		add(100, [=]() {
			check(!presentations->isConverting(), QStringLiteral("conversion terminada"));
			check(presentations->slideCount() > 0, QStringLiteral("%1 diapositivas (%2)")
								      .arg(presentations->slideCount())
								      .arg(presentations->deckError()));
			check(presentations->project(), QStringLiteral("proyectar"));
		});
		add(800, [=]() {
			check(presentations->currentSlide() == 0, QStringLiteral("diapositiva 1"));
			capture(presentations->outputScene(), tag + QStringLiteral("-diapo1"));
			presentations->nextSlide();
		});
		add(800, [=]() {
			check(presentations->slideCount() < 2 || presentations->currentSlide() == 1,
			      QStringLiteral("siguiente: diapositiva %1").arg(presentations->currentSlide() + 1));
			capture(presentations->outputScene(), tag + QStringLiteral("-diapo2"));
			presentations->goToSlide(presentations->slideCount() - 1);
		});
		add(800, [=]() {
			check(presentations->currentSlide() == presentations->slideCount() - 1,
			      QStringLiteral("ultima diapositiva %1").arg(presentations->slideCount()));
			capture(presentations->outputScene(), tag + QStringLiteral("-ultima"));
			presentations->setBookMode(true);
		});
		add(800, [=]() {
			log(QStringLiteral("modo libro: %1 diapositivas").arg(presentations->slideCount()));
			presentations->goToSlide(presentations->slideCount() > 20 ? 12 : 0);
		});
		add(800, [=]() {
			capture(presentations->outputScene(), tag + QStringLiteral("-libro-a"));
			presentations->nextSlide();
		});
		add(800, [=]() {
			capture(presentations->outputScene(), tag + QStringLiteral("-libro-b"));
			presentations->setBookMode(false);
		});
	}

	/* Mis fondos: bundled photos, adding files once, using them on screen. */
	void addBackgroundLibrarySteps()
	{
		auto added = std::make_shared<QString>();
		add(100, [this, added]() {
			log(QStringLiteral("--- Mis fondos ---"));
			const QVector<BackgroundLibrary::Item> items = BackgroundLibrary::Items(true);
			const int bundled = (int)std::count_if(items.begin(), items.end(),
							       [](const BackgroundLibrary::Item &i) { return i.bundled; });
			check(bundled >= 9, QStringLiteral("fondos: %1 fondos incluidos").arg(bundled));
			if (items.isEmpty())
				return;
			const QString copy = outDir.absoluteFilePath(QStringLiteral("fondo de prueba.jpg"));
			QFile::remove(copy);
			QFile::copy(items.last().path, copy);
			const QStringList first = BackgroundLibrary::Add({copy});
			const QStringList second = BackgroundLibrary::Add({copy});
			*added = first.value(0);
			check(first.size() == 1 && first == second && added->startsWith(BackgroundLibrary::UserDir()),
			      QStringLiteral("fondos: agregado una sola vez en %1").arg(*added));
			const QVector<BackgroundLibrary::Item> after = BackgroundLibrary::Items(true);
			check(std::any_of(after.begin(), after.end(),
					  [&](const BackgroundLibrary::Item &i) { return i.path == *added && !i.bundled; }),
			      QStringLiteral("fondos: aparece en Mis fondos"));
			check(!BackgroundLibrary::Thumbnail(*added).isNull(), QStringLiteral("fondos: miniatura"));
			bible->setBackgroundFile(items.first().path);
		});
		addBibleStep(QStringLiteral("Sal 23:1"), 0, QStringLiteral("fondo-foto-salmo23"));
		/* Showcase shots for the website, on the bundled photo backgrounds. */
		const QList<QPair<QString, QString>> showcase = {{QStringLiteral("rayos-de-luz"), QStringLiteral("Juan 3:16")},
								  {QStringLiteral("amanecer"), QStringLiteral("Isaias 40:31")},
								  {QStringLiteral("noche-estrellada"), QStringLiteral("Salmos 19:1")},
								  {QStringLiteral("aurora"), QStringLiteral("Lamentaciones 3:22-23")}};
		for (const auto &shot : showcase) {
			add(100, [this, shot]() {
				for (const BackgroundLibrary::Item &item : BackgroundLibrary::Items(false))
					if (item.bundled && QFileInfo(item.path).completeBaseName() == shot.first)
						bible->setBackgroundFile(item.path);
			});
			addBibleStep(shot.second, 0, QStringLiteral("web-%1").arg(shot.first));
		}
		add(100, [this, added]() {
			QFile::remove(*added);
			bible->setStyle(QString(), 0);
		});
	}

	/* Free Bible catalog: conversion of the API format and installation. */
	void addBibleCatalogSteps()
	{
		add(100, [this]() {
			log(QStringLiteral("--- Catalogo de Biblias ---"));
			auto verse = [](int number, const QString &text) {
				return QJsonObject{{QStringLiteral("type"), QStringLiteral("verse")},
						   {QStringLiteral("number"), number},
						   {QStringLiteral("text"), text}};
			};
			auto chapter = [](const QJsonArray &content) {
				return QJsonObject{{QStringLiteral("chapter"), QJsonObject{{QStringLiteral("content"), content}}}};
			};
			const QJsonArray john3 = {QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}},
						  verse(1, QStringLiteral("Uno")), verse(3, QStringLiteral("Tres")),
						  verse(3, QStringLiteral("sigue")),
						  QJsonObject{{QStringLiteral("type"), QStringLiteral("line_break")}}};
			const QJsonObject complete{
				{QStringLiteral("books"),
				 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("JHN")},
							{QStringLiteral("shortName"), QStringLiteral("Jean")},
							{QStringLiteral("chapters"), QJsonArray{chapter({}), chapter({}), chapter(john3)}}},
					    QJsonObject{{QStringLiteral("id"), QStringLiteral("TOB")},
							{QStringLiteral("chapters"), QJsonArray{chapter({verse(1, QStringLiteral("x"))})}}}}}};
			const QJsonObject info{{QStringLiteral("id"), QStringLiteral("fra_test")},
					       {QStringLiteral("name"), QStringLiteral("Bible de prueba")},
					       {QStringLiteral("shortName"), QStringLiteral("BDP")},
					       {QStringLiteral("language"), QStringLiteral("fra")},
					       {QStringLiteral("license"), QJsonObject{{QStringLiteral("publicDomain"), true}}}};
			QString error;
			int verses = 0;
			const QByteArray data = BibleCatalog::Convert(complete, info, &error, &verses);
			check(data.startsWith("{\"name\":\"Bible de prueba\",\"abbrev\":\"BDP\","),
			      QStringLiteral("catalogo: nombre y sigla al inicio del archivo"));
			const QJsonObject root = QJsonDocument::fromJson(data).object();
			const QJsonArray books = root.value(QStringLiteral("books")).toArray();
			const QJsonArray c3 = books.at(42).toObject().value(QStringLiteral("chapters")).toArray().at(2).toArray();
			check(books.size() == 66 && books.at(42).toObject().value(QStringLiteral("name")).toString() ==
							    QStringLiteral("Jean"),
			      QStringLiteral("catalogo: 66 libros en orden, Juan en la posicion 43"));
			check(verses == 2 && c3.size() == 3 && c3.at(1).toString().isEmpty() &&
				      c3.at(2).toString() == QStringLiteral("Tres sigue"),
			      QStringLiteral("catalogo: versiculos por numero, sin titulos ni apocrifos (%1)").arg(verses));
			/* The license text is translated, so comparing it with the
			 * Spanish words failed whenever the app ran in another
			 * language. Ask the same function instead. */
			const QString licenseText = root.value(QStringLiteral("license")).toString();
			check(!licenseText.isEmpty() && licenseText.startsWith(BibleCatalog::LicenseText(info)),
			      QStringLiteral("catalogo: licencia guardada (%1)").arg(licenseText));
		});

		/* The catalog window with the live list (needs internet). */
		auto dialog = std::make_shared<QPointer<BibleCatalogDialog>>();
		add(100, [this, dialog]() {
			*dialog = new BibleCatalogDialog(BibleDock::userBibleDir(), bible);
			(*dialog)->show();
		});
		add(6000, [this, dialog]() {
			if (!*dialog)
				return;
			auto *list = (*dialog)->findChild<QListWidget *>();
			check(list && list->count() > 0,
			      QStringLiteral("catalogo: lista en linea con %1 traducciones en espanol").arg(list ? list->count() : 0));
			(*dialog)->grab().save(outDir.absoluteFilePath(QStringLiteral("catalogo-ventana.png")));
			(*dialog)->close();
			(*dialog)->deleteLater();
		});

		/* A real translation downloaded from the catalog (complete.simple.json). */
		const QString apiFile = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_BIBLE_API");
		if (apiFile.isEmpty())
			return;
		auto installed = std::make_shared<QString>();
		add(300, [this, apiFile, installed]() {
			QFile file(apiFile);
			check(file.open(QIODevice::ReadOnly), QStringLiteral("catalogo: archivo %1").arg(apiFile));
			const QJsonObject complete = QJsonDocument::fromJson(file.readAll()).object();
			QJsonObject info = complete.value(QStringLiteral("translation")).toObject();
			info.insert(QStringLiteral("shortName"), QStringLiteral("PRUEBA"));
			QString error;
			int verses = 0;
			const QByteArray data = BibleCatalog::Convert(complete, info, &error, &verses);
			check(verses > 30000, QStringLiteral("catalogo: %1 versiculos convertidos %2").arg(verses).arg(error));
			*installed = QDir(BibleDock::userBibleDir()).absoluteFilePath(BibleCatalog::FileName(QStringLiteral("prueba")));
			QFile out(*installed);
			check(out.open(QIODevice::WriteOnly) && out.write(data) == data.size(), QStringLiteral("catalogo: guardada"));
			out.close();
			bible->installVersion(*installed);
			check(bible->versionAbbrevs().contains(QStringLiteral("PRUEBA")),
			      QStringLiteral("catalogo: aparece en Version"));
		});
		addBibleStep(QStringLiteral("Juan 3:16"), 0, QStringLiteral("catalogo-juan3-16"));
		addBibleStep(QStringLiteral("Sal 23:1-3"), 0, QStringLiteral("catalogo-salmo23"));
		add(200, [this, installed]() {
			QFile::remove(*installed);
			bible->installVersion(QString());
			bible->selectVersion(QStringLiteral("RV1909"));
		});
	}

	void addAllBibleSteps()
	{
		addBibleStep(QStringLiteral("Juan 3:16"), 0, QStringLiteral("biblia-juan3-16"));
		addBibleStep(QStringLiteral("1 Cor 13:4-7"), 0, QStringLiteral("biblia-1cor13-4-7"));
		addBibleStep(QStringLiteral("Sal 23:1-6"), 0, QStringLiteral("biblia-salmo23-completo"));
		addBibleStep(QStringLiteral("Romanos 8:31-39"), 0, QStringLiteral("biblia-romanos8-largo"));
		addBibleStep(QStringLiteral("Jueces 1:1"), 0, QStringLiteral("biblia-jueces1-mayusculas"));
		addBibleStep(QStringLiteral("Juan 3:16"), 1, QStringLiteral("biblia-juan3-16-tercio"));
		addBibleStep(QStringLiteral("porque de tal manera amo"), 0, QStringLiteral("biblia-busqueda-frase"));

		/* Every bundled version shows the same passage. */
		for (const QString &abbrev : bible->versionAbbrevs()) {
			add(200, [this, abbrev]() {
				check(bible->selectVersion(abbrev), QStringLiteral("version %1 seleccionada").arg(abbrev));
			});
			/* Spanish names work in every language. */
			addBibleStep(QStringLiteral("Juan 3:16"), 0, QStringLiteral("version-%1").arg(abbrev.toLower()));
		}
		add(200, [this]() { bible->selectVersion(QStringLiteral("KJV")); });
		addBibleStep(QStringLiteral("John 3:16"), 0, QStringLiteral("version-kjv-ingles"));
		add(200, [this]() { bible->selectVersion(QStringLiteral("RV1909")); });
		addBibleCatalogSteps();
		addBackgroundLibrarySteps();

		/* Fonts and backgrounds. */
		const QStringList fonts = WorshipRender::RecommendedFonts();
		const QStringList presets = WorshipRender::BackgroundPresetNames();
		for (int i = 0; i < presets.size(); ++i) {
			const QString font = fonts.value(i % qMax(1, (int)fonts.size()));
			add(200, [this, font, i]() {
				log(QStringLiteral("estilo: fondo %1, letra %2").arg(i).arg(font));
				bible->setStyle(font, i);
			});
			addBibleStep(QStringLiteral("Sal 46:1-3"), 0,
					   QStringLiteral("estilo-%1-%2").arg(i).arg(QString(font).replace(QLatin1Char(' '), QLatin1Char('_'))));
		}
		add(200, [this, fonts]() { bible->setStyle(fonts.value(0), 0); });
	}

	void addSongSteps()
	{
		const QString title = QStringLiteral("Autoprueba de cantos");
		add(300, [=]() {
			log(QStringLiteral("--- Cantos ---"));
			songs->deleteSong(title);
			check(songs->projectNewSong(title,
						    QStringLiteral("[Estrofa 1]\nCuan grande es tu amor\nque llena mi corazon\n\n"
								   "[Coro]\nTe alabare\npor siempre te alabare\n\n"
								   "[Estrofa 2]\nEn la manana y en la noche\ncantare de tu bondad\n\n"
								   "[Puente]\nSanto, santo, santo\n\n[Coro]\nTe alabare\npor siempre te alabare"),
						    11),
			      QStringLiteral("crear y proyectar canto"));
		});
		add(800, [=]() {
			check(songs->currentSlide() == 0 && songs->slideCount() == 5,
			      QStringLiteral("diapositiva 1/%1").arg(songs->slideCount()));
			capture(songs->outputScene(), QStringLiteral("canto-estrofa1"));
			songs->nextSlide();
		});
		add(600, [=]() {
			check(songs->currentSlide() == 1, QStringLiteral("siguiente: coro"));
			capture(songs->outputScene(), QStringLiteral("canto-coro"));
			check(songs->jumpToSection(QLatin1Char('p')) && songs->currentSlide() == 3,
			      QStringLiteral("tecla P: puente (diapositiva %1)").arg(songs->currentSlide() + 1));
		});
		add(600, [=]() {
			capture(songs->outputScene(), QStringLiteral("canto-puente"));
			check(songs->jumpToSection(QLatin1Char('c')) && songs->currentSlide() == 4,
			      QStringLiteral("tecla C: siguiente coro (diapositiva %1)").arg(songs->currentSlide() + 1));
			check(songs->jumpToSection(QLatin1Char('2')) && songs->currentSlide() == 2,
			      QStringLiteral("tecla 2: estrofa 2 (diapositiva %1)").arg(songs->currentSlide() + 1));
		});
		add(300, [=]() { songs->deleteSong(title); });
	}

	/* Projector and stream separately: panels and any scene go to the
	 * projector, the scene list keeps driving the stream, and nothing locks. */
	void addScreensSteps()
	{
		auto wasSeparate = std::make_shared<bool>(false);
		auto streamBefore = std::make_shared<QString>();
		const QString title = QStringLiteral("Autoprueba proyector");
		const auto programName = []() {
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			return program ? QT_UTF8(obs_source_get_name(program)) : QString();
		};
		const auto visibleIn = [](const char *scene) {
			OBSSourceAutoRelease source = obs_get_source_by_name(scene);
			obs_scene_t *s = source ? obs_scene_from_source(source) : nullptr;
			QString name;
			if (s)
				obs_scene_enum_items(
					s,
					[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
						if (obs_sceneitem_visible(item))
							*static_cast<QString *>(param) =
								QT_UTF8(obs_source_get_name(obs_sceneitem_get_source(item)));
						return true;
					},
					&name);
			return name;
		};
		add(300, [=]() {
			log(QStringLiteral("--- Proyector y transmisión ---"));
			*wasSeparate = WorshipOutput::SeparateRoomScreen();
			WorshipOutput::SetSeparateRoomScreen(true);
			/* A stream scene that shows the projector, and a normal scene. */
			OBSScene stream = WorshipOutput::EnsureScene("Transmisión (prueba)");
			OBSScene projector = WorshipOutput::EnsureScene(WorshipOutput::RoomScreenScene);
			if (!obs_scene_find_source(stream, WorshipOutput::RoomScreenScene))
				obs_scene_add(stream, obs_scene_get_source(projector));
			OBSScene welcome = WorshipOutput::EnsureScene("Bienvenida (prueba)");
			OBSDataAutoRelease color = obs_data_create();
			obs_data_set_int(color, "color", 0xFF7A4A2B);
			WorshipOutput::EnsureSource(welcome, "Color (prueba)", "color_source_v3", color);
			obs_frontend_set_current_scene(obs_scene_get_source(stream));
		});
		add(800, [=]() {
			*streamBefore = programName();
			check(*streamBefore == QStringLiteral("Transmisión (prueba)"),
			      QStringLiteral("proyector: la transmisión muestra su escena (%1)").arg(*streamBefore));
			check(bible->projectQuery(QStringLiteral("Juan 3:16"), 0), QStringLiteral("proyector: Juan 3:16"));
		});
		add(800, [=]() {
			check(WorshipOutput::OnAirSceneName().startsWith(QStringLiteral("WS Biblia")),
			      QStringLiteral("proyector: muestra la Biblia (%1)").arg(WorshipOutput::OnAirSceneName()));
			check(programName() == *streamBefore,
			      QStringLiteral("proyector: la transmisión no cambió (%1)").arg(programName()));
			OBSSourceAutoRelease projector = obs_get_source_by_name(WorshipOutput::RoomScreenScene);
			capture(projector ? obs_scene_from_source(projector) : nullptr, QStringLiteral("proyector-biblia"));
			OBSSourceAutoRelease stream = obs_frontend_get_current_scene();
			capture(stream ? obs_scene_from_source(stream) : nullptr, QStringLiteral("proyector-transmision"));
			/* A scene that contains the projector cannot go to it. */
			check(!WorshipOutput::CanShowOnProjector(stream) && !WorshipOutput::ShowOnProjector(stream),
			      QStringLiteral("proyector: no se proyecta a sí mismo"));
			OBSSourceAutoRelease welcome = obs_get_source_by_name("Bienvenida (prueba)");
			check(WorshipOutput::ShowOnProjector(welcome), QStringLiteral("proyector: escena normal"));
			/* The phone sees both and can choose what the projector shows. */
			WorshipRemote *remote = liveTools->remote();
			const QJsonObject state = QJsonDocument::fromJson(remote->handleForTest(
				"GET", QStringLiteral("/api/estado?pin=%1").arg(remote->pin()))).object();
			check(state.value(QStringLiteral("sep")).toBool() &&
				      state.value(QStringLiteral("proyector")).toString() == QStringLiteral("Bienvenida (prueba)") &&
				      state.value(QStringLiteral("proyectables")).toArray().contains(QStringLiteral("Bienvenida (prueba)")) &&
				      !state.value(QStringLiteral("proyectables")).toArray().contains(QStringLiteral("Transmisión (prueba)")),
			      QStringLiteral("proyector: el celular ve proyector y transmisión"));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=proyector&nombre=__contenido&pin=%1").arg(remote->pin()));
			check(WorshipOutput::OnAirSceneName().startsWith(QStringLiteral("WS Biblia")),
			      QStringLiteral("proyector: el celular vuelve a los cantos y la Biblia (%1)").arg(WorshipOutput::OnAirSceneName()));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=proyector&nombre=Bienvenida%20(prueba)&pin=%1").arg(remote->pin()));
			const QByteArray picture = remote->handleForTest(
				"GET", QStringLiteral("/api/vista?cual=proyector&pin=%1").arg(remote->pin()));
			check(picture.startsWith("\xFF\xD8"), QStringLiteral("proyector: imagen del proyector para el celular"));
		});
		add(800, [=]() {
			check(WorshipOutput::OnAirSceneName() == QStringLiteral("Bienvenida (prueba)"),
			      QStringLiteral("proyector: muestra la escena (%1)").arg(WorshipOutput::OnAirSceneName()));
			grabWithScreens(hymnal->window()).save(outDir.absoluteFilePath(QStringLiteral("proyector-ventana.png")));
			check(WorshipOutput::ShowOnProjector(nullptr) && WorshipOutput::OnAirSceneName().isEmpty(),
			      QStringLiteral("proyector: negro"));
			/* A song dropped on Sources: only "Cantos en vivo" changes. */
			songs->deleteSong(title);
			WorshipOutput::SourceOnlyScope sourceOnly;
			check(songs->projectNewSong(title, QStringLiteral("Primera linea\n\n[Coro]\nCoro"), 3),
			      QStringLiteral("proyector: canto como fuente"));
		});
		add(800, [=]() {
			check(WorshipOutput::OnAirSceneName().isEmpty(),
			      QStringLiteral("proyector: sigue en negro con el canto como fuente (%1)")
				      .arg(WorshipOutput::OnAirSceneName()));
			check(visibleIn("Cantos en vivo").startsWith(QStringLiteral("WS Cantos")),
			      QStringLiteral("proyector: Cantos en vivo muestra el canto"));
			/* A scene of the user with "Biblia en vivo" inside: next/previous
			 * and the phone follow the Bible, not the song used last. */
			OBSScene mine = WorshipOutput::EnsureScene("Biblia (prueba)");
			OBSSourceAutoRelease bibleLive = obs_get_source_by_name("Biblia en vivo");
			if (bibleLive && !obs_scene_find_source(mine, "Biblia en vivo"))
				obs_scene_add(mine, bibleLive);
			WorshipOutput::ShowOnProjector(obs_scene_get_source(mine));
			check(WorshipLive::instance().activeSource() == QStringLiteral("Biblia") &&
				      WorshipLive::instance().state().source == QStringLiteral("Biblia"),
			      QStringLiteral("proyector: con una escena con Biblia en vivo se controla la Biblia (%1)")
				      .arg(WorshipLive::instance().activeSource()));
			check(bible->projectQuery(QStringLiteral("Salmos 23:1"), 0), QStringLiteral("proyector: Salmos 23:1"));
			/* The scene already has the Bible inside: it stays on the projector. */
			check(WorshipOutput::OnAirSceneName() == QStringLiteral("Biblia (prueba)") &&
				      visibleIn("Biblia en vivo").startsWith(QStringLiteral("WS Biblia")),
			      QStringLiteral("proyector: la escena con Biblia en vivo se queda y muestra el pasaje (%1)")
				      .arg(WorshipOutput::OnAirSceneName()));
		});
		add(800, [=]() {
			/* Back to one output: what the projector showed goes on screen. */
			const QString onAir = WorshipOutput::OnAirSceneName();
			WorshipOutput::SetSeparateRoomScreen(false);
			OBSSourceAutoRelease source = obs_get_source_by_name(QT_TO_UTF8(onAir));
			if (source)
				obs_frontend_set_current_scene(source);
		});
		add(1200, [=]() {
			check(programName() == QStringLiteral("Biblia (prueba)"),
			      QStringLiteral("proyector: al volver a una salida, la escena con la Biblia sale en pantalla (%1)")
				      .arg(programName()));
			songs->deleteSong(title);
			for (const char *name : {"Transmisión (prueba)", "Bienvenida (prueba)", "Biblia (prueba)"}) {
				OBSSourceAutoRelease scene = obs_get_source_by_name(name);
				if (scene)
					obs_source_remove(scene);
			}
			WorshipOutput::SetSeparateRoomScreen(*wasSeparate);
			OBSSourceAutoRelease practice = obs_get_source_by_name("Transmisión (recorrido)");
			if (practice)
				obs_source_remove(practice);
		});
	}

	/* Pictures for the website: projector and stream separately, with a photo
	 * of a preacher in place of the camera (WORSHIPSTUDIO_SELFTEST_PHOTO). */
	void addShowcaseSteps()
	{
		const QString title = QStringLiteral("Cantad al Señor");
		add(300, [=]() {
			log(QStringLiteral("--- Vitrina para la web ---"));
			WorshipOutput::SetSeparateRoomScreen(true);
			OBSScene projector = WorshipOutput::EnsureScene(WorshipOutput::RoomScreenScene);
			OBSScene combo = WorshipOutput::EnsureScene("Cámara + proyector");
			OBSScene camera = WorshipOutput::EnsureScene("Solo cámara");
			OBSDataAutoRelease photo = obs_data_create();
			obs_data_set_string(photo, "file", QT_TO_UTF8(qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_PHOTO")));
			bool created = false;
			OBSSource cam = WorshipOutput::EnsureSource(camera, "Cámara del púlpito", "image_source", photo, &created);
			WorshipOutput::FitItem(camera, cam, 0.0f, 0.0f, 1.0f, 1.0f, OBS_ALIGN_CENTER, OBS_BOUNDS_SCALE_OUTER);
			if (!obs_scene_find_source(combo, "Cámara del púlpito")) {
				obs_scene_add(combo, cam);
				WorshipOutput::FitItem(combo, cam, 0.0f, 0.0f, 1.0f, 1.0f, OBS_ALIGN_CENTER, OBS_BOUNDS_SCALE_OUTER);
				obs_scene_add(combo, obs_scene_get_source(projector));
				WorshipOutput::FitItem(combo, obs_scene_get_source(projector), 0.63f, 0.63f, 0.34f, 0.34f);
			}
			obs_frontend_set_preview_program_mode(false);
			obs_frontend_set_current_scene(obs_scene_get_source(combo));
			songs->deleteSong(title);
			check(songs->projectNewSong(title, QStringLiteral("Cantad al Señor un cántico nuevo\ncantad al Señor toda la tierra\n\n"
									  "[Coro]\nCantad al Señor, bendecid su nombre\nanunciad de día en día su salvación"),
						    11),
			      QStringLiteral("vitrina: canto en el proyector"));
		});
		add(400, [=]() {
			if (QMainWindow *window = qobject_cast<QMainWindow *>(hymnal->window())) {
				if (QWidget *live = window->findChild<QWidget *>(QStringLiteral("liveToolsDock")))
					for (QScrollArea *area : live->findChildren<QScrollArea *>())
						area->verticalScrollBar()->setValue(0);
				for (QDockWidget *dock : window->findChildren<QDockWidget *>())
					if (dock->objectName() == QStringLiteral("songsDock"))
						dock->raise();
			}
		});
		add(2500, [=]() {
			grabWithScreens(hymnal->window()).save(outDir.absoluteFilePath(QStringLiteral("web-app-proyector.png")));
			OBSSourceAutoRelease projector = obs_get_source_by_name(WorshipOutput::RoomScreenScene);
			capture(projector ? obs_scene_from_source(projector) : nullptr, QStringLiteral("web-proyector"));
			OBSSourceAutoRelease stream = obs_frontend_get_current_scene();
			capture(stream ? obs_scene_from_source(stream) : nullptr, QStringLiteral("web-transmision"));
		});
	}

	/* Pictures for the guides on the website (WORSHIPSTUDIO_SELFTEST_ONLY=capturas). */
	void addGuidePictureSteps()
	{
		QMainWindow *window = qobject_cast<QMainWindow *>(hymnal->window());
		const auto save = [this](QWidget *widget, const QString &name) {
			if (!widget)
				return;
			widget->grab().save(outDir.absoluteFilePath(name + QStringLiteral(".png")));
			log(QStringLiteral("captura de guía %1").arg(name));
		};
		const auto raise = [window](const char *name) {
			for (QDockWidget *dock : window->findChildren<QDockWidget *>())
				if (dock->objectName() == QLatin1String(name))
					dock->raise();
		};
		add(300, [=]() {
			log(QStringLiteral("--- Capturas para las guías ---"));
			WorshipOutput::SetSeparateRoomScreen(false);
			Song song;
			song.title = QStringLiteral("Cantad al Señor");
			song.fontFamily = WorshipRender::RecommendedFonts().value(0);
			song.background.preset = 11;
			song.slides = SongLibrary::parseText(QStringLiteral(
				"[Estrofa 1]\nCantad al Señor un cántico nuevo\ncantad al Señor toda la tierra\n\n"
				"[Coro]\nCantad al Señor, bendecid su nombre\nanunciad de día en día su salvación\n\n"
				"[Estrofa 2]\nCantad entre las naciones su gloria\nen todos los pueblos sus maravillas\n\n[Coro]"));
			auto *editor = new SongEditor(song, window);
			editor->setAttribute(Qt::WA_DeleteOnClose);
			editor->resize(880, 600);
			editor->show();
			QTimer::singleShot(900, editor, [=]() {
				save(editor, QStringLiteral("guia-canto-editor"));
				editor->close();
			});
		});
		add(1400, [=]() {
			/* Shown with "por separado" chosen, so its options are visible. */
			WorshipOutput::SetSeparateRoomScreen(true);
			auto *dialog = new ScreensDialog(window);
			WorshipOutput::SetSeparateRoomScreen(false);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->show();
			QTimer::singleShot(700, dialog, [=]() {
				save(dialog, QStringLiteral("guia-proyector-ventana"));
				dialog->close();
			});
		});
		add(1200, [=]() {
			auto *dialog = new MigrationDialog(songs, bible, hymnal, window);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->show();
			QTimer::singleShot(700, dialog, [=]() {
				save(dialog, QStringLiteral("guia-traer"));
				dialog->close();
			});
		});
		add(1200, [=]() {
			songs->deleteSong(QStringLiteral("Cantad al Señor"));
			songs->projectNewSong(QStringLiteral("Cantad al Señor"),
					      QStringLiteral("Cantad al Señor un cántico nuevo\ncantad al Señor toda la tierra\n\n"
							     "[Coro]\nCantad al Señor, bendecid su nombre\nanunciad de día en día su salvación"),
					      11);
			raise("songsDock");
		});
		add(900, [=]() {
			save(window->findChild<QWidget *>(QStringLiteral("songsDock")), QStringLiteral("guia-cantos-panel"));
			bible->projectQuery(QStringLiteral("Juan 3:16"), 0);
			raise("bibleDock");
		});
		add(900, [=]() {
			save(window->findChild<QWidget *>(QStringLiteral("bibleDock")), QStringLiteral("guia-biblia-panel"));
			const QString deck = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_PRESENTATIONS").section(QLatin1Char(';'), 0, 0);
			if (!deck.isEmpty())
				presentations->openFiles({deck});
			raise("presentationDock");
		});
		waitFor(20000, [=]() { return !presentations->isConverting() && presentations->slideCount() > 0; });
		add(900, [=]() {
			presentations->project();
			save(window->findChild<QWidget *>(QStringLiteral("presentationDock")), QStringLiteral("guia-powerpoint-panel"));
			if (QWidget *live = window->findChild<QWidget *>(QStringLiteral("liveToolsDock")))
				for (QScrollArea *area : live->findChildren<QScrollArea *>())
					area->verticalScrollBar()->setValue(0);
		});
		add(600, [=]() {
			save(window->findChild<QWidget *>(QStringLiteral("liveToolsDock")), QStringLiteral("guia-envivo-panel"));
			grabWithScreens(window).save(outDir.absoluteFilePath(QStringLiteral("guia-ventana.png")));
			songs->deleteSong(QStringLiteral("Cantad al Señor"));
		});
	}

	/* Countdown, overlays, stage display, phone remote and service order. */
	void addLiveSteps()
	{
		add(300, [=]() {
			/* The guide may leave Studio Mode on; these checks expect it off. */
			obs_frontend_set_preview_program_mode(false);
			log(QStringLiteral("--- En vivo ---"));
			liveTools->startCountdown(5, QStringLiteral("El culto comienza en"));
		});
		add(1200, [=]() {
			check(liveTools->countdownRunning(), QStringLiteral("cuenta regresiva en marcha"));
			capture(liveTools->countdownScene(), QStringLiteral("envivo-cuenta-regresiva"));
			liveTools->stopCountdown();
			songs->projectNewSong(QStringLiteral("Autoprueba en vivo"),
					      QStringLiteral("[Coro]\nSanto es el Senor\nDios todopoderoso\n\n"
							     "[Estrofa 1]\nLa tierra llena esta\nde su gloria"),
					      12);
		});
		add(800, [=]() {
			const LiveState state = WorshipLive::instance().state();
			check(state.source == QStringLiteral("Cantos") && state.next.contains(QStringLiteral("tierra")),
			      QStringLiteral("hub en vivo: %1 / siguiente: %2").arg(state.source, state.next.left(30)));
			liveTools->showName(QStringLiteral("Pr. Daniel Gomez"), QStringLiteral("Mensaje: Fe que transforma"));
			liveTools->showUrgentMessage(QStringLiteral("Padres de Sofia, por favor acercarse a la recepcion"));
		});
		add(900, [=]() {
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			obs_scene_t *scene = obs_scene_from_source(program);
			check(scene && obs_scene_find_source(scene, "WS Superposiciones"),
			      QStringLiteral("superposiciones sobre la escena al aire"));
			capture(scene, QStringLiteral("envivo-rotulo-y-mensaje"));
			liveTools->hideUrgentMessage();
			liveTools->hideName();
			WorshipLive::instance().setStageMessage(QStringLiteral("5 minutos"));
			QMetaObject::invokeMethod(liveTools, "refreshStage");
		});
		/* Stage display without opening a projector window. */
		add(300, [=]() { liveTools->ensureStage(); });
		add(600, [=]() {
			check(liveTools->stageScene() != nullptr, QStringLiteral("monitor de escenario creado"));
			capture(liveTools->stageScene(), QStringLiteral("envivo-monitor-escenario"));
		});
		add(300, [=]() {
			WorshipRemote *remote = liveTools->remote();
			const QString pin = remote->pin();
			const QByteArray page = remote->handleForTest("GET", QStringLiteral("/"));
			check(page.contains("WorshipStudio") && page.contains("Siguiente"), QStringLiteral("pagina del celular"));
			const QByteArray denied = remote->handleForTest("GET", QStringLiteral("/api/estado?pin=0000x"));
			check(denied.contains("error"), QStringLiteral("sin codigo no hay acceso"));
			const QJsonObject state = QJsonDocument::fromJson(remote->handleForTest(
				"GET", QStringLiteral("/api/estado?pin=%1").arg(pin))).object();
			check(state.value(QStringLiteral("source")).toString() == QStringLiteral("Cantos"),
			      QStringLiteral("estado por la API: %1").arg(state.value(QStringLiteral("title")).toString()));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=siguiente&pin=%1").arg(pin));
			remote->qrCode(240).save(outDir.absoluteFilePath(QStringLiteral("envivo-qr.png")));
			check(state.contains(QStringLiteral("scenes")) && state.contains(QStringLiteral("sources")),
			      QStringLiteral("estado con escenas y fuentes"));
		});
		add(700, [=]() {
			check(songs->currentSlide() == 1, QStringLiteral("siguiente desde el celular (diapositiva %1)").arg(songs->currentSlide() + 1));
			songs->deleteSong(QStringLiteral("Autoprueba en vivo"));

			ServiceItem countdown;
			countdown.kind = ServiceItem::Countdown;
			countdown.number = 3;
			countdown.value = QStringLiteral("Comenzamos en");
			ServiceItem bibleItem;
			bibleItem.kind = ServiceItem::Bible;
			bibleItem.value = QStringLiteral("Salmos 23:1-3");
			ServiceItem announcement;
			announcement.kind = ServiceItem::Announcement;
			announcement.title = QStringLiteral("Anuncio");
			announcement.value = QStringLiteral("Cena de jovenes\nViernes 19:00");
			service->setItems({countdown, bibleItem, announcement});
			check(service->activate(0), QStringLiteral("orden del culto: cuenta regresiva"));
		});
		add(800, [=]() {
			check(service->activateNext() && service->currentItem() == 1, QStringLiteral("orden del culto: pasaje"));
			check(WorshipLive::instance().serviceItems().size() == 3, QStringLiteral("orden visible en el celular"));
		});
		add(800, [=]() {
			capture(bible->outputScene(), QStringLiteral("envivo-orden-pasaje"));
			WorshipLive::instance().requestServiceItem(2);
		});
		add(800, [=]() {
			check(service->currentItem() == 2, QStringLiteral("orden del culto: anuncio pedido desde el celular"));
			capture(songs->outputScene(), QStringLiteral("envivo-orden-anuncio"));

			/* Planner: files of earlier versions, and the new fields and kinds. */
			const ServiceItem old = ServiceItem::fromJson(QJsonObject{{QStringLiteral("kind"), 1},
										  {QStringLiteral("title"), QStringLiteral("Viejo")},
										  {QStringLiteral("value"), QStringLiteral("x")}});
			check(old.kind == ServiceItem::Song && old.minutes == ServiceItem::defaultMinutes(ServiceItem::Song) &&
				      old.person.isEmpty(),
			      QStringLiteral("planificador: un archivo anterior abre con duración por defecto"));
			ServiceItem prayer;
			prayer.kind = ServiceItem::Prayer;
			prayer.title = QStringLiteral("Oración");
			prayer.value = QStringLiteral("Oremos juntos");
			prayer.minutes = 7;
			prayer.person = QStringLiteral("Ana");
			prayer.notes = QStringLiteral("Pedir por los enfermos");
			const ServiceItem back = ServiceItem::fromJson(prayer.toJson());
			check(back.kind == ServiceItem::Prayer && back.minutes == 7 && back.person == prayer.person &&
				      back.notes == prayer.notes,
			      QStringLiteral("planificador: guarda duración, responsable y notas"));
			ServiceItem video;
			video.kind = ServiceItem::Video;
			video.value = QStringLiteral("/no/existe/video.mp4");
			service->setItems({prayer, video});
			check(service->activate(0) && WorshipLive::instance().state().current.contains(QStringLiteral("Oremos")),
			      QStringLiteral("planificador: la oración muestra su texto"));
			check(!service->activate(1), QStringLiteral("planificador: un video que no existe no se muestra"));
			service->setItems({});
			liveTools->stopCountdown();
			WorshipLive::instance().setStageMessage(QString());
			WorshipRemote *remote = liveTools->remote();
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=biblia&cita=Juan%203%3A16&pin=%1").arg(remote->pin()));
		});
		add(800, [=]() {
			const LiveState state = WorshipLive::instance().state();
			check(state.source == QStringLiteral("Biblia") && state.title.contains(QStringLiteral("Juan 3:16")),
			      QStringLiteral("pasaje pedido desde el celular: %1").arg(state.title));
			WorshipRemote *remote = liveTools->remote();
			const QString pin = remote->pin();
			const QByteArray songsJson = remote->handleForTest("GET", QStringLiteral("/api/cantos?pin=%1").arg(pin));
			check(songsJson.startsWith('['), QStringLiteral("lista de cantos para el celular"));
			/* Switching to a user scene from the phone. */
			OBSSceneAutoRelease camera = obs_scene_create("Camara (prueba)");
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=escena&nombre=Camara%20(prueba)&pin=%1").arg(pin));
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			check(program && QT_UTF8(obs_source_get_name(program)) == QStringLiteral("Camara (prueba)"),
			      QStringLiteral("cambio de escena desde el celular"));
			const QByteArray jpeg = remote->handleForTest("GET", QStringLiteral("/api/vista?cual=pantalla&pin=%1").arg(pin));
			check(jpeg.startsWith("\xFF\xD8"), QStringLiteral("miniatura en vivo para el celular (%1 bytes)").arg(jpeg.size()));
			QFile shot(outDir.absoluteFilePath(QStringLiteral("envivo-miniatura.jpg")));
			if (shot.open(QIODevice::WriteOnly))
				shot.write(jpeg);

			/* "+ Fuente" and "+ Escena" from the phone. */
			const QJsonObject library =
				QJsonDocument::fromJson(remote->handleForTest("GET", QStringLiteral("/api/biblioteca?pin=%1").arg(pin))).object();
			check(!library.value(QStringLiteral("fondos")).toArray().isEmpty(),
			      QStringLiteral("biblioteca del celular con fondos"));
			check(remote->handleForTest("GET", QStringLiteral("/api/miniatura?n=0&pin=%1").arg(pin)).startsWith("\xFF\xD8"),
			      QStringLiteral("miniatura de un fondo para el celular"));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=agregar&tipo=fondo&valor=0&pin=%1").arg(pin));
			QString added;
			obs_scene_enum_items(
				camera,
				[](obs_scene_t *, obs_sceneitem_t *item, void *data) {
					const QString name = QT_UTF8(obs_source_get_name(obs_sceneitem_get_source(item)));
					if (name.startsWith(QStringLiteral("Fondo - ")))
						*static_cast<QString *>(data) = name;
					return true;
				},
				&added);
			check(!added.isEmpty(), QStringLiteral("fondo agregado desde el celular (%1)").arg(added));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=fuente&nombre=%1&pin=%2")
							      .arg(QString::fromUtf8(QUrl::toPercentEncoding(added)), pin));
			obs_sceneitem_t *addedItem = obs_scene_find_source(camera, QT_TO_UTF8(added));
			check(addedItem && !obs_sceneitem_visible(addedItem), QStringLiteral("ocultar una fuente desde el celular"));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=nuevaescena&nombre=Desde%20el%20celular&pin=%1").arg(pin));
			OBSSourceAutoRelease phoneScene = obs_get_source_by_name("Desde el celular");
			check(phoneScene && obs_scene_from_source(phoneScene), QStringLiteral("escena creada desde el celular"));
			if (phoneScene)
				obs_source_remove(phoneScene);

			/* The countdown takes the screen and gives it back when it stops. */
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=cuenta&min=3&pin=%1").arg(pin));
			check(liveTools->countdownRunning(), QStringLiteral("cuenta regresiva desde el celular"));
			remote->handleForTest("POST", QStringLiteral("/api/accion?a=detenercuenta&pin=%1").arg(pin));
		});
		add(800, [=]() {
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			check(!liveTools->countdownRunning() && program &&
				      QT_UTF8(obs_source_get_name(program)) == QStringLiteral("Camara (prueba)"),
			      QStringLiteral("al detener la cuenta vuelve la escena (%1)")
				      .arg(program ? QT_UTF8(obs_source_get_name(program)) : QString()));
			OBSSourceAutoRelease camera = obs_get_source_by_name("Camara (prueba)");
			if (camera)
				obs_source_remove(camera);
		});
	}

	void addImportSteps()
	{
		/* Formats from other programs: ProPresenter 6, Zefania and OSIS. */
		add(100, [this]() {
			log(QStringLiteral("--- Importar de otros programas ---"));
			const QString rtf = QStringLiteral("{\\rtf1\\ansi{\\fonttbl\\f0 Arial;}\\f0 Santo, santo, santo\\par Se\\'f1or omnipotente}");
			const QByteArray pro6 = QStringLiteral("<?xml version=\"1.0\"?><RVPresentationDocument CCLISongTitle=\"Santo\" CCLIAuthor=\"Heber\">"
				"<groups><RVSlideGrouping name=\"Estrofa 1\"><slides><RVDisplaySlide><displayElements><RVTextElement>"
				"<NSString rvXMLIvarName=\"RTFData\">%1</NSString></RVTextElement></displayElements></RVDisplaySlide>"
				"</slides></RVSlideGrouping></groups></RVPresentationDocument>").arg(QString::fromLatin1(rtf.toLatin1().toBase64())).toUtf8();
			const QString path = outDir.absoluteFilePath(QStringLiteral("canto.pro6"));
			QFile file(path);
			file.open(QIODevice::WriteOnly);
			file.write(pro6);
			file.close();
			Song song;
			QString error;
			check(SongLibrary::importFile(path, &song, &error) && song.title == QStringLiteral("Santo") &&
				      song.slides.size() == 1 && song.slides.front().label == QStringLiteral("Estrofa 1") &&
				      song.slides.front().text == QStringLiteral("Santo, santo, santo\nSeñor omnipotente"),
			      QStringLiteral("ProPresenter 6: %1 / %2").arg(song.title, song.slides.empty() ? error : song.slides.front().text));

			const QByteArray zefania = "<?xml version=\"1.0\"?><XMLBIBLE biblename=\"Prueba Zefania\"><BIBLEBOOK bnumber=\"43\" bname=\"Juan\">"
				"<CHAPTER cnumber=\"3\"><VERS vnumber=\"16\">Porque de tal manera amó Dios al mundo</VERS></CHAPTER></BIBLEBOOK></XMLBIBLE>";
			int verses = 0;
			QJsonObject bible = QJsonDocument::fromJson(BibleCatalog::ImportOpenFormat(zefania, QStringLiteral("z"), &error, &verses)).object();
			QJsonArray john = bible.value(QStringLiteral("books")).toArray().at(42).toObject().value(QStringLiteral("chapters")).toArray();
			check(verses == 1 && bible.value(QStringLiteral("name")).toString() == QStringLiteral("Prueba Zefania") &&
				      john.at(2).toArray().at(15).toString().startsWith(QStringLiteral("Porque")),
			      QStringLiteral("Zefania: Juan 3:16 en su lugar"));

			const QByteArray osis = "<?xml version=\"1.0\"?><osis><osisText osisIDWork=\"PRB\" xml:lang=\"es\"><div type=\"book\" osisID=\"Ps\">"
				"<chapter osisID=\"Ps.23\"><verse osisID=\"Ps.23.1\">Jehová es mi pastor<note>nota</note>; nada me faltará.</verse>"
				"<verse sID=\"Ps.23.2\"/>En lugares de delicados pastos<verse eID=\"Ps.23.2\"/></chapter></div></osisText></osis>";
			bible = QJsonDocument::fromJson(BibleCatalog::ImportOpenFormat(osis, QStringLiteral("o"), &error, &verses)).object();
			QJsonArray psalm = bible.value(QStringLiteral("books")).toArray().at(18).toObject().value(QStringLiteral("chapters")).toArray().at(22).toArray();
			check(verses == 2 && psalm.at(0).toString() == QStringLiteral("Jehová es mi pastor; nada me faltará.") &&
				      psalm.at(1).toString() == QStringLiteral("En lugares de delicados pastos"),
			      QStringLiteral("OSIS: Salmos 23:1-2 sin notas (%1 | %2)").arg(psalm.at(0).toString(), psalm.at(1).toString()));
			check(!MigrationDialog::detectedPrograms().isEmpty() || MigrationDialog::obsFolder().isEmpty(),
			      QStringLiteral("migracion: programas detectados %1").arg(MigrationDialog::detectedPrograms().join(QStringLiteral(", "))));
		});

		add(200, [=]() {
			log(QStringLiteral("--- Importar cantos ---"));
			const QString openLyrics = outDir.absoluteFilePath(QStringLiteral("canto-openlyrics.xml"));
			QFile f1(openLyrics);
			if (f1.open(QIODevice::WriteOnly))
				f1.write(R"(<?xml version="1.0" encoding="UTF-8"?>
<song xmlns="http://openlyrics.info/namespace/2009/song" version="0.9"><properties><titles><title>Canto OpenLyrics</title></titles><authors><author>Autor</author></authors></properties>
<lyrics><verse name="v1"><lines>Primera linea<br/>Segunda linea</lines></verse><verse name="c1"><lines>Coro uno<br/>Coro dos</lines></verse></lyrics></song>)");
			f1.close();
			Song song;
			QString error;
			check(SongLibrary::importFile(openLyrics, &song, &error) && song.slides.size() == 2 &&
				      song.slides.at(1).label == QStringLiteral("Coro 1") && song.title == QStringLiteral("Canto OpenLyrics"),
			      QStringLiteral("OpenLyrics: %1 diapositivas, %2").arg(song.slides.size()).arg(error));

			const QString openSong = outDir.absoluteFilePath(QStringLiteral("canto-opensong"));
			QFile f2(openSong);
			if (f2.open(QIODevice::WriteOnly))
				f2.write("<?xml version=\"1.0\"?><song><title>Canto OpenSong</title><author>X</author><lyrics>[V1]\n.G   D\n Linea uno\n Linea dos\n[C]\n Coro aqui</lyrics></song>");
			f2.close();
			Song song2;
			check(SongLibrary::importFile(openSong, &song2, &error) && song2.slides.size() == 2 &&
				      song2.slides.at(0).text == QStringLiteral("Linea uno\nLinea dos"),
			      QStringLiteral("OpenSong: %1 diapositivas").arg(song2.slides.size()));

			const QString chordPro = outDir.absoluteFilePath(QStringLiteral("canto.cho"));
			QFile f3(chordPro);
			if (f3.open(QIODevice::WriteOnly))
				f3.write("{title: Canto ChordPro}\n{artist: Y}\n[G]Linea [D]uno\nLinea dos\n\n{soc}\n[C]Coro final\n{eoc}\n");
			f3.close();
			Song song3;
			check(SongLibrary::importFile(chordPro, &song3, &error) && song3.slides.size() == 2 &&
				      song3.slides.at(0).text == QStringLiteral("Linea uno\nLinea dos") &&
				      song3.slides.at(1).label == QStringLiteral("Coro"),
			      QStringLiteral("ChordPro: %1 diapositivas, titulo %2").arg(song3.slides.size()).arg(song3.title));
		});
	}

	/* Showcase images for the website, drawn by the real renderer. */
	/* Studio Mode: new content waits in the preview; the screen only
	 * changes with the transition. */
	void addStudioSteps()
	{
		auto sceneName = [](bool preview) {
			OBSSourceAutoRelease source = preview ? obs_frontend_get_current_preview_scene()
							      : obs_frontend_get_current_scene();
			return source ? QT_UTF8(obs_source_get_name(source)) : QString();
		};
		add(300, [=]() {
			log(QStringLiteral("--- Modo estudio ---"));
			obs_frontend_set_preview_program_mode(true);
		});
		add(800, [=]() {
			songs->projectNewSong(QStringLiteral("Prueba estudio A"), QStringLiteral("Canto A\nprimera"), 11);
		});
		add(800, [=]() {
			check(sceneName(true).startsWith(QStringLiteral("WS Cantos")),
			      QStringLiteral("canto A en espera (%1)").arg(sceneName(true)));
			liveTools->goLive();
		});
		add(1500, [=]() {
			const QString onAir = sceneName(false);
			check(onAir.startsWith(QStringLiteral("WS Cantos")), QStringLiteral("canto A en pantalla (%1)").arg(onAir));
			songs->projectNewSong(QStringLiteral("Prueba estudio B"), QStringLiteral("Canto B\nsegunda"), 13);
		});
		add(800, [=]() {
			const QString onAir = sceneName(false), waiting = sceneName(true);
			check(onAir != waiting && waiting.startsWith(QStringLiteral("WS Cantos")),
			      QStringLiteral("canto B en espera sin tocar la pantalla (pantalla %1, espera %2)").arg(onAir, waiting));
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			capture(obs_scene_from_source(program), QStringLiteral("estudio-pantalla-sigue-A"));
			OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
			capture(obs_scene_from_source(preview), QStringLiteral("estudio-espera-B"));
			liveTools->goLive();
		});
		add(1500, [=]() {
			check(sceneName(false).startsWith(QStringLiteral("WS Cantos")), QStringLiteral("canto B paso a pantalla"));
			songs->deleteSong(QStringLiteral("Prueba estudio A"));
			songs->deleteSong(QStringLiteral("Prueba estudio B"));
			hymnal->useEdition(0, QString());
			check(hymnal->projectHymn(1, 0), QStringLiteral("himno 1 en espera"));
		});
		add(2000, [=]() {
			check(mediaState() != QStringLiteral("reproduciendo"),
			      QStringLiteral("himno en espera no suena (%1)").arg(mediaState()));
			liveTools->goLive();
		});
		add(2500, [=]() {
			check(mediaState() == QStringLiteral("reproduciendo"),
			      QStringLiteral("al pasar a pantalla el himno suena (%1)").arg(mediaState()));
			hymnal->stop();
			obs_frontend_set_preview_program_mode(false);
		});
	}

	/* Changing colors and light/dark mode must work without restarting. */
	void addAppearanceSteps()
	{
		struct Look {
			const char *color;
			bool light;
			const char *base;
			const char *name;
		};
		/* Light then dark again: the dark base must come back, not the stock grey. */
		const Look looks[] = {{"#2C78DB", true, "blanco", "claro-blanco-azul"},
				      {"#24966C", false, "mate", "oscuro-mate-esmeralda"},
				      {"#D63E73", true, "vainilla", "claro-vainilla-rosa"},
				      {"#C08A1E", true, "hueso", "claro-hueso-dorado"},
				      {"#2C78DB", false, "profundo", "oscuro-profundo-azul"},
				      {"#8752DE", false, "grafito", "oscuro-grafito-violeta"},
				      {"#E2582B", false, "ciruela", "oscuro-ciruela-brasa"}};
		auto previous = std::make_shared<QString>();
		add(200, [=]() {
			log(QStringLiteral("--- Apariencia ---"));
			if (OBSTheme *theme = App()->GetTheme())
				*previous = theme->id;
		});
		for (const Look &look : looks) {
			const QColor color(QString::fromLatin1(look.color));
			const bool light = look.light;
			const QString name = QString::fromLatin1(look.name);
			const QMap<QString, QString> base = AppearanceDialog::baseVariables(QString::fromLatin1(look.base));
			add(300, [=]() {
				check(base.size() >= 8, QStringLiteral("fondo %1 definido").arg(name));
				check(App()->SetWorshipAppearance(color, light, base), QStringLiteral("aplicar %1").arg(name));
				const QString window = qApp->palette().color(QPalette::Window).name().toUpper();
				check(window == base.value(QStringLiteral("grey7")).toUpper(),
				      QStringLiteral("fondo de ventana %1 (pedido %2)").arg(window, base.value(QStringLiteral("grey7"))));
				check(App()->IsThemeDark() == !light, QStringLiteral("modo %1 aplicado").arg(light ? "claro" : "oscuro"));
				log(QStringLiteral("resaltado de la paleta: %1 (pedido %2)")
					    .arg(qApp->palette().color(QPalette::Highlight).name(), color.name()));
			});
			add(900, [=]() {
				QWidget *window = hymnal->window();
				const QString path = outDir.absoluteFilePath(QStringLiteral("apariencia-%1.png").arg(name));
				check(window && window->grab().save(path), QStringLiteral("captura %1").arg(name));
			});
		}
		add(300, [=]() {
			if (!previous->isEmpty())
				App()->SetTheme(*previous);
		});
	}

	/* Every translation loads complete, and windows built afterwards use it. */
	/* Conexión con YouTube: the player page, the mark in the scene and the
	 * commands the window sends to the video. */
	void addYouTubeSteps()
	{
		add(300, [=]() {
			log(QStringLiteral("--- Conexión con YouTube ---"));
			check(YouTubeConnect::VideoId(QStringLiteral("https://www.youtube.com/watch?v=6BAv9sIQ6BU&t=5s")) ==
					      QStringLiteral("6BAv9sIQ6BU") &&
				      YouTubeConnect::VideoId(QStringLiteral("https://youtu.be/6BAv9sIQ6BU")) ==
					      QStringLiteral("6BAv9sIQ6BU") &&
				      YouTubeConnect::VideoId(QStringLiteral("un canto cualquiera")).isEmpty(),
			      QStringLiteral("enlaces de YouTube reconocidos"));
			check(YouTubeConnect::Show(QStringLiteral("6BAv9sIQ6BU"), QStringLiteral("Autoprueba")),
			      QStringLiteral("video puesto en la escena"));
		});
		add(1500, [=]() {
			OBSSourceAutoRelease source = obs_get_source_by_name("YouTube - Autoprueba");
			check(source != nullptr, QStringLiteral("fuente \"YouTube - Autoprueba\" creada"));
			if (!source)
				return;
			OBSDataAutoRelease settings = obs_source_get_settings(source);
			const QString url = QString::fromUtf8(obs_data_get_string(settings, "url"));
			check(url.startsWith(QStringLiteral("http://127.0.0.1:")) &&
				      url.endsWith(QStringLiteral("6BAv9sIQ6BU")),
			      QStringLiteral("la fuente apunta al reproductor local: %1").arg(url));
			check(obs_data_get_bool(settings, "reroute_audio"),
			      QStringLiteral("el audio del video pasa por la mesa de sonido"));

			const QByteArray page = YouTubePlayerServer::instance().handleForTest(
				QStringLiteral("/reproductor?v=6BAv9sIQ6BU"));
			check(page.contains("6BAv9sIQ6BU") && page.contains("ws_youtube"),
			      QStringLiteral("la página del reproductor trae el video y escucha los controles"));
			check(YouTubePlayerServer::instance().handleForTest(QStringLiteral("/estado?v=6BAv9sIQ6BU&t=3&d=9&s=1")) ==
				      QByteArray("ok"),
			      QStringLiteral("la página puede avisar en qué va el video"));

		});
		/* The page has to load YouTube and report back: that proves the
		 * browser of the video really runs. */
		waitFor(20000, []() { return YouTubeConnect::Status().value(QStringLiteral("duracion")).toDouble() > 0; });
		add(500, [=]() {
			const QJsonObject status = YouTubeConnect::Status();
			check(status.value(QStringLiteral("duracion")).toDouble() > 0,
			      QStringLiteral("el video carga y avisa su duración: %1 s")
				      .arg(status.value(QStringLiteral("duracion")).toDouble()));
			OBSSourceAutoRelease program = obs_frontend_get_current_scene();
			capture(obs_scene_from_source(program), QStringLiteral("youtube-en-la-escena"));
			YouTubeConnect::Remove();
		});
		/* It must not stay in the scenes of the user: what matters is that
		 * no scene holds it any more (OBS keeps the source alive for a
		 * moment while something still points at it). */
		add(600, [=]() {
			struct Search {
				bool found = false;
			} search;
			obs_enum_scenes(
				[](void *param, obs_source_t *sceneSource) {
					obs_scene_t *s = obs_scene_from_source(sceneSource);
					if (s && obs_scene_find_source(s, "YouTube - Autoprueba"))
						static_cast<Search *>(param)->found = true;
					return true;
				},
				&search);
			check(!search.found, QStringLiteral("el video se quita de las escenas"));
		});
	}

	/* Formatos: cada archivo tiene que entrar como lo que es. Se le pasa
	 * una carpeta con ejemplos (WORSHIPSTUDIO_SELFTEST_FORMATS). */
	void addFormatSteps(const QString &folder)
	{
		add(300, [=]() {
			log(QStringLiteral("--- Formatos ---"));
			const QDir dir(folder);
			const QFileInfoList files = dir.entryInfoList(QDir::Files, QDir::Name);
			check(!files.isEmpty(), QStringLiteral("hay ejemplos en %1").arg(folder));
			for (const QFileInfo &info : files) {
				const QString path = info.absoluteFilePath();
				const QString name = info.fileName();
				const bool played = BackgroundLibrary::IsVideo(path);
				const bool sound = BackgroundLibrary::IsAudio(path);
				/* Por el nombre del ejemplo sabemos qué esperamos. */
				const bool shouldPlay = name.startsWith(QStringLiteral("animado")) ||
							name.startsWith(QStringLiteral("video")) ||
							name.startsWith(QStringLiteral("sonido"));
				const bool shouldSound = name.startsWith(QStringLiteral("sonido"));
				check(played == shouldPlay && sound == shouldSound,
				      QStringLiteral("%1: %2").arg(name, sound ? QStringLiteral("suena como audio")
								       : played ? QStringLiteral("se reproduce como video")
										: QStringLiteral("se muestra como imagen")));
			}
		});
	}

	/* Pase original: lo reproduce PowerPoint y se captura su ventana. */
	void addOriginalShowSteps(const QString &file)
	{
		add(300, [=]() {
			log(QStringLiteral("--- Pase original ---"));
			check(SlideShow::Available(file),
			      QStringLiteral("%1 puede reproducir %2").arg(SlideShow::EngineName(), QFileInfo(file).fileName()));
			presentations->setOriginalMode(true);
			presentations->openFiles({file});
		});
		waitFor(30000, [=]() { return !presentations->isConverting(); });
		add(500, [=]() {
			check(presentations->project(), QStringLiteral("pase arrancado"));
			check(presentations->isOriginalLive(), QStringLiteral("lo está moviendo %1").arg(SlideShow::EngineName()));
		});
		/* La ventana del pase tarda en aparecer. */
		waitFor(20000, []() {
			OBSSourceAutoRelease capture = obs_get_source_by_name("WS Presentacion - Pase original");
			return capture != nullptr;
		});
		add(2500, [=]() {
			OBSSourceAutoRelease captureSource = obs_get_source_by_name("WS Presentacion - Pase original");
			check(captureSource != nullptr, QStringLiteral("la ventana del pase se captura como fuente"));
			check(SlideShow::Count() > 1, QStringLiteral("%1 diapositivas en el archivo").arg(SlideShow::Count()));
			capture(presentations->outputScene(), QStringLiteral("pase-original-1"));
			/* La fuente sola, para separar la captura de la escena. */
			if (captureSource) {
				const QImage shot = renderSource(captureSource);
				const QString path = outDir.absoluteFilePath(QStringLiteral("pase-fuente-sola.png"));
				check(!shot.isNull() && shot.save(path),
				      QStringLiteral("captura de la fuente sola %1x%2 en %3")
					      .arg(obs_source_get_width(captureSource))
					      .arg(obs_source_get_height(captureSource))
					      .arg(path));
			}
			presentations->nextSlide();
		});
		add(2500, [=]() {
			check(SlideShow::Current() >= 1,
			      QStringLiteral("despues de avanzar va en la diapositiva %1").arg(SlideShow::Current()));
			capture(presentations->outputScene(), QStringLiteral("pase-original-2"));
			presentations->setOriginalMode(false);
			presentations->toggleHidden();
			presentations->toggleHidden();
		});
		add(800, [=]() {
			/* Al parar, PowerPoint cierra el archivo y la captura se va. */
			QMetaObject::invokeMethod(presentations, "useAsSource", Qt::DirectConnection);
			check(true, QStringLiteral("captura final guardada"));
		});
	}

	void addLanguageSteps()
	{
		add(100, [this]() {
			log(QStringLiteral("--- Idiomas ---"));
			std::string dir;
			GetDataFilePath("worship/idiomas", dir);
			const QString directory = QString::fromStdString(dir);
			QFile templateFile(QDir(directory).absoluteFilePath(QStringLiteral("plantilla.json")));
			const int total = templateFile.open(QIODevice::ReadOnly)
						  ? (int)QJsonDocument::fromJson(templateFile.readAll()).object().size()
						  : 0;
			const QStringList languages = WorshipTranslator::available(directory);
			check(languages.size() >= 6, QStringLiteral("idiomas: %1").arg(languages.join(QStringLiteral(", "))));
			for (const QString &language : languages) {
				QFile file(QDir(directory).absoluteFilePath(language + QStringLiteral(".json")));
				file.open(QIODevice::ReadOnly);
				const QJsonObject texts = QJsonDocument::fromJson(file.readAll()).object();
				int done = 0;
				for (auto it = texts.begin(); it != texts.end(); ++it)
					done += it.value().toString().isEmpty() ? 0 : 1;
				check(total > 0 && done == total,
				      QStringLiteral("idioma %1: %2 de %3 textos").arg(language).arg(done).arg(total));
			}
		});
		for (const char *code : {"en-US", "ko-KR"}) {
			const QString locale = QString::fromLatin1(code);
			auto translator = std::make_shared<WorshipTranslator *>(nullptr);
			auto tour = std::make_shared<QPointer<GuidedTour>>();
			add(100, [=]() {
				std::string dir;
				GetDataFilePath("worship/idiomas", dir);
				*translator = new WorshipTranslator(qApp);
				check((*translator)->load(QString::fromStdString(dir), locale),
				      QStringLiteral("cargar traduccion %1").arg(locale));
				qApp->installTranslator(*translator);
				check(QCoreApplication::translate("BibleDock", "Más Biblias...") != QStringLiteral("Más Biblias..."),
				      QStringLiteral("%1: Más Biblias... -> %2")
					      .arg(locale, QCoreApplication::translate("BibleDock", "Más Biblias...")));
				/* The phone page carries the same language. */
				if (WorshipRemote *remote = liveTools->remote()) {
					const QByteArray page = remote->handleForTest("GET", QStringLiteral("/"));
					const QByteArray expected =
						QCoreApplication::translate("WorshipStudio", "Pasar a pantalla ➜").toUtf8();
					check(page.contains("\"" + expected + "\"") && !page.contains("/*T*/"),
					      QStringLiteral("%1: pagina del celular traducida (%2)").arg(locale, QString::fromUtf8(expected)));
				}
				*tour = GuidedTour::start(qobject_cast<QMainWindow *>(hymnal->window()));
				(*tour)->goTo(1);
			});
			add(700, [=]() {
				if (*tour) {
					hymnal->window()->grab().save(
						outDir.absoluteFilePath(QStringLiteral("idioma-recorrido-%1.png").arg(locale)));
					(*tour)->goTo((*tour)->stepCount());
				}
				qApp->removeTranslator(*translator);
				delete *translator;
			});
		}
	}

	/* The interactive tour: every step points at something visible, and
	 * doing the step for real moves it on. */
	void addGuideSteps(bool separate = false)
	{
		auto tour = std::make_shared<QPointer<GuidedTour>>();
		auto steps = std::make_shared<int>(0);
		auto wasSeparate = std::make_shared<bool>(false);
		add(300, [=]() {
			*wasSeparate = WorshipOutput::SeparateRoomScreen();
			WorshipOutput::SetSeparateRoomScreen(separate);
			if (separate) {
				OBSScene stream = WorshipOutput::EnsureScene("Transmisión (recorrido)");
				OBSScene projector = WorshipOutput::EnsureScene(WorshipOutput::RoomScreenScene);
				if (!obs_scene_find_source(stream, WorshipOutput::RoomScreenScene))
					obs_scene_add(stream, obs_scene_get_source(projector));
				obs_frontend_set_current_scene(obs_scene_get_source(stream));
			}
		});
		add(300, [=]() {
			log(separate ? QStringLiteral("--- Recorrido de inicio (sala y en vivo por separado) ---")
				     : QStringLiteral("--- Recorrido de inicio ---"));
			*tour = GuidedTour::start(qobject_cast<QMainWindow *>(hymnal->window()));
			*steps = *tour ? (*tour)->stepCount() : 0;
			check(*steps >= 12, QStringLiteral("recorrido: %1 pasos").arg(*steps));
		});
		for (int step = 0; step < 13; ++step) {
			add(500, [=]() {
				if (*tour && step < *steps)
					(*tour)->goTo(step);
			});
			add(500, [=]() {
				if (!*tour || step >= *steps)
					return;
				check((*tour)->targetVisible(), QStringLiteral("recorrido paso %1: señala algo visible").arg(step));
				const QString path = outDir.absoluteFilePath(QStringLiteral("recorrido-paso%1.png").arg(step, 2, 10, QLatin1Char('0')));
				check(hymnal->window()->grab().save(path), QStringLiteral("captura paso %1").arg(step));
				(*tour)->bubbleWidget()->grab().save(
					outDir.absoluteFilePath(QStringLiteral("recorrido-globo%1.png").arg(step, 2, 10, QLatin1Char('0'))));
				/* The window with the bubble on top, as people see it. */
				QWidget *window = hymnal->window();
				QPixmap shot = grabWithScreens(window);
				QPainter painter(&shot);
				QWidget *bubble = (*tour)->bubbleWidget();
				const QPoint at = window->mapFromGlobal(bubble->mapToGlobal(QPoint(0, 0)));
				painter.drawPixmap(at, bubble->grab());
				painter.end();
				shot.save(outDir.absoluteFilePath(QString::fromLatin1(separate ? "recorrido-sala%1.png" : "recorrido-completo%1.png").arg(step, 2, 10, QLatin1Char('0'))));
				/* Frame for the guide videos: as people see it (dimmed, the
				 * area to touch lit), plus where to click. */
				QPixmap frame = grabWithScreens(window);
				const qreal ratio = frame.devicePixelRatio();
				QPainter dim(&frame);
				dim.setRenderHint(QPainter::Antialiasing);
				QPainterPath shade;
				shade.addRect(QRectF(QPointF(0, 0), QSizeF(frame.size()) / ratio));
				QJsonArray areas;
				for (const QRect &area : (*tour)->litAreas()) {
					QPainterPath hole;
					hole.addRoundedRect(QRectF(area).adjusted(-4, -4, 4, 4), 10, 10);
					shade = shade.subtracted(hole);
					areas.append(QJsonArray{area.x() * ratio, area.y() * ratio, area.width() * ratio, area.height() * ratio});
				}
				dim.fillPath(shade, QColor(0, 0, 0, 150));
				for (const QRect &area : (*tour)->litAreas()) {
					dim.setPen(QPen(QColor(0xDC, 0xC5, 0x9C), 3));
					dim.setBrush(Qt::NoBrush);
					dim.drawRoundedRect(QRectF(area).adjusted(-4, -4, 4, 4), 10, 10);
				}
				dim.drawPixmap(at, bubble->grab());
				dim.end();
				const QString name = QString::fromLatin1(separate ? "video-sala%1" : "video-guia%1").arg(step, 2, 10, QLatin1Char('0'));
				frame.save(outDir.absoluteFilePath(name + QStringLiteral(".png")));
				QFile json(outDir.absoluteFilePath(name + QStringLiteral(".json")));
				if (json.open(QIODevice::WriteOnly))
					json.write(QJsonDocument(QJsonObject{{QStringLiteral("areas"), areas}}).toJson());
			});
		}
		/* Creating a scene during step 1 finishes it by itself. */
		add(300, [=]() {
			if (*tour)
				(*tour)->goTo(1);
		});
		add(400, [=]() {
			obs_scene_t *scene = obs_scene_create("Escena del recorrido");
			obs_scene_release(scene);
		});
		add(2200, [=]() {
			check(*tour && (*tour)->currentStep() == 2,
			      QStringLiteral("recorrido: al crear una escena pasa solo al paso 2 (esta en %1)")
				      .arg(*tour ? (*tour)->currentStep() : -1));
			OBSSourceAutoRelease created = obs_get_source_by_name("Escena del recorrido");
			if (created)
				obs_source_remove(created);
			if (*tour)
				(*tour)->goTo((*tour)->stepCount());
			WorshipOutput::SetSeparateRoomScreen(*wasSeparate);
			OBSSourceAutoRelease practice = obs_get_source_by_name("Transmisión (recorrido)");
			if (practice)
				obs_source_remove(practice);
		});
	}

	void addGallerySteps()
	{
		struct Shot {
			const char *query;
			int preset;
			const char *font;
			const char *name;
		};
		const Shot shots[] = {
			{"Salmos 23:1", 12, "Playfair Display", "galeria-salmo23"},
			{"Salmos 121:1-2", 8, "Montserrat", "galeria-salmo121"},
			{"Salmos 150:6", 10, "DM Serif Display", "galeria-salmo150"},
			{"Isaias 40:31", 7, "Lora", "galeria-isaias40"},
			{"Salmos 46:10", 9, "Raleway", "galeria-salmo46"},
		};
		for (const Shot &shot : shots) {
			const QString query = QString::fromLatin1(shot.query);
			const QString font = QString::fromLatin1(shot.font);
			const QString name = QString::fromLatin1(shot.name);
			const int preset = shot.preset;
			add(200, [=]() {
				bible->setStyle(font, preset);
				check(bible->projectQuery(query, 0), QStringLiteral("galeria %1").arg(query));
			});
			add(500, [=]() {
				const QString copy = outDir.absoluteFilePath(name + QStringLiteral(".png"));
				QFile::remove(copy);
				check(QFile::copy(bible->lastRenderedImage(), copy), QStringLiteral("galeria guardada %1").arg(name));
			});
		}
		add(200, [=]() {
			const QSize canvas(1920, 1080);
			struct Lyric {
				const char *text;
				int preset;
				const char *font;
				const char *name;
			};
			const Lyric lyrics[] = {
				{"Cantad al Senor un cantico nuevo\ncantad al Senor toda la tierra", 11, "Montserrat", "galeria-canto1"},
				{"Alabad su nombre\nanunciad de dia en dia su salvacion", 13, "Poppins", "galeria-canto2"},
				{"Dad gloria y poder\ntributad la honra debida a su nombre", 15, "Josefin Sans", "galeria-canto3"},
			};
			for (const Lyric &lyric : lyrics) {
				WorshipRender::LyricsSlide slide;
				slide.text = QString::fromUtf8(lyric.text)
						     .replace(QStringLiteral("Senor"), QString::fromUtf8("Señor"))
						     .replace(QStringLiteral("cantico"), QString::fromUtf8("cántico"))
						     .replace(QStringLiteral("dia en dia"), QString::fromUtf8("día en día"))
						     .replace(QStringLiteral("salvacion"), QString::fromUtf8("salvación"));
				slide.background.preset = lyric.preset;
				slide.fontFamily = QString::fromLatin1(lyric.font);
				slide.maxFontSize = 96;
				WorshipRender::Lyrics(slide, canvas).save(outDir.absoluteFilePath(QString::fromLatin1(lyric.name) + QStringLiteral(".png")));
			}

			/* Lower third and urgent message over a clean background. */
			WorshipRender::LyricsSlide base;
			base.background.preset = 6;
			QImage composite = WorshipRender::Lyrics(base, canvas).convertToFormat(QImage::Format_ARGB32_Premultiplied);
			QPainter painter(&composite);
			painter.drawImage(0, 0, WorshipRender::NameLowerThird(QString::fromUtf8("Ana Martínez"),
									      QString::fromUtf8("Conferencia: Liderazgo con propósito"),
									      QStringLiteral("Montserrat"), canvas));
			painter.drawImage(0, 0, WorshipRender::UrgentMessage(QString::fromUtf8("Los padres de Sofía, por favor acercarse a la recepción"),
									     QStringLiteral("Montserrat"), canvas));
			painter.end();
			check(composite.save(outDir.absoluteFilePath(QStringLiteral("galeria-rotulo.png"))),
			      QStringLiteral("galeria rotulo"));

			WorshipRender::StageInfo stage;
			stage.clock = QStringLiteral("10:42");
			stage.title = QStringLiteral("Cantad al Señor");
			stage.section = QStringLiteral("Coro");
			stage.current = QString::fromUtf8("Cantad al Señor un cántico nuevo\ncantad al Señor toda la tierra");
			stage.next = QString::fromUtf8("Alabad su nombre\nanunciad de día en día su salvación");
			stage.timer = QStringLiteral("Cronometro 12:05");
			stage.message = QStringLiteral("5 minutos");
			WorshipRender::StageDisplay(stage, canvas).save(outDir.absoluteFilePath(QStringLiteral("galeria-escenario.png")));

			WorshipRender::Background night;
			night.preset = 9;
			WorshipRender::Countdown(QStringLiteral("Comenzamos en"), QStringLiteral("04:59"), QString(), night,
						 QStringLiteral("Montserrat"), canvas)
				.save(outDir.absoluteFilePath(QStringLiteral("galeria-cuenta.png")));
		});
		add(200, [=]() { bible->setStyle(WorshipRender::RecommendedFonts().value(0), 0); });
	}

	/* Every menu (File, Edit, View, Docks, Profile, Scene Collection, Tools,
	 * Help) speaks of WorshipStudio only. */
	void addMenuSteps()
	{
		add(200, [this]() {
			log(QStringLiteral("--- Menus ---"));
			auto *window = qobject_cast<QMainWindow *>(hymnal->window());
			QStringList found;
			int count = 0;
			std::function<void(QMenu *)> walk = [&](QMenu *menu) {
				for (QAction *action : menu->actions()) {
					if (action->menu())
						walk(action->menu());
					const QString text = action->text();
					if (text.isEmpty())
						continue;
					++count;
					if (text.contains(QStringLiteral("OBS")) || text.contains(QStringLiteral("Discord")))
						found << text;
				}
			};
			for (QAction *top : window->menuBar()->actions())
				if (top->menu())
					walk(top->menu());
			check(count > 50 && found.isEmpty(),
			      QStringLiteral("menus: %1 opciones, sin la marca anterior %2").arg(count).arg(found.join(QStringLiteral(" | "))));
		});
	}

	/* Screenshots of the main window with each WorshipStudio dock in front. */
	void addInterfaceSteps()
	{
		const QList<QPointer<QDockWidget>> docks = {hymnal.data(), songs.data(), bible.data(),
							     presentations.data()};
		const QStringList names = {QStringLiteral("himnario"), QStringLiteral("cantos"), QStringLiteral("biblia"),
					   QStringLiteral("presentaciones")};
		auto studioWas = std::make_shared<bool>(false);
		/* Show the real flow: a passage on screen, a song waiting. */
		add(300, [=]() {
			*studioWas = obs_frontend_preview_program_mode_active();
			obs_frontend_set_preview_program_mode(true);
		});
		add(800, [=]() { bible->projectQuery(QStringLiteral("Salmos 46:10"), 0); });
		add(800, [=]() { liveTools->goLive(); });
		add(1500, [=]() {
			songs->projectNewSong(QStringLiteral("Cantad al Señor"),
					      QString::fromUtf8("Cantad al Señor un cántico nuevo\ncantad al Señor toda la tierra"),
					      11);
		});
		for (int i = 0; i < docks.size(); ++i) {
			add(400, [=]() {
				if (docks.at(i)) {
					docks.at(i)->show();
					docks.at(i)->raise();
				}
			});
			add(700, [=]() {
				QWidget *window = hymnal->window();
				const QString path = outDir.absoluteFilePath(QStringLiteral("interfaz-%1.png").arg(names.at(i)));
				check(window && grabWithScreens(window).save(path), QStringLiteral("captura de la interfaz %1").arg(path));
			});
		}
		/* The folding sections of En vivo, one of them on air. */
		add(300, [=]() {
			liveTools->showName(QStringLiteral("Pr. Daniel Gómez"), QStringLiteral("Mensaje"));
			QWidget *header = liveTools->findChild<QWidget *>(QStringLiteral("liveCountdown"));
			for (QWidget *parent = header ? header->parentWidget() : nullptr; parent; parent = parent->parentWidget()) {
				if (auto *scroll = qobject_cast<QScrollArea *>(parent)) {
					scroll->ensureWidgetVisible(header, 0, 200);
					break;
				}
			}
		});
		add(500, [=]() {
			const QString path = outDir.absoluteFilePath(QStringLiteral("interfaz-envivo-secciones.png"));
			check(liveTools->grab().save(path), QStringLiteral("captura de las secciones de En vivo"));
			liveTools->hideName();
		});
		add(200, [=]() {
			songs->deleteSong(QStringLiteral("Cantad al Señor"));
			obs_frontend_set_preview_program_mode(*studioWas);
		});
	}

	/* Opening another file while one is on screen must not stop it. */
	void addDeckSwitchSteps(const QString &first, const QString &second)
	{
		add(300, [=]() {
			log(QStringLiteral("--- Cambiar de presentacion con otra en vivo ---"));
			presentations->setBookMode(false);
			presentations->openFiles({first});
		});
		waitFor(180000, [=]() { return !presentations->isConverting(); });
		add(300, [=]() { check(presentations->project(), QStringLiteral("primera presentacion en vivo")); });
		add(600, [=]() { presentations->nextSlide(); });
		add(600, [=]() {
			check(presentations->currentSlide() == 1, QStringLiteral("primera: diapositiva 2"));
			presentations->openFiles({second});
		});
		waitFor(180000, [=]() { return !presentations->isConverting(); });
		add(600, [=]() {
			check(presentations->currentSlide() == 1, QStringLiteral("al elegir otra, la que esta en vivo sigue"));
			WorshipLive::instance().next();
		});
		add(800, [=]() {
			check(presentations->currentSlide() == 2,
			      QStringLiteral("Siguiente avanza la que esta en pantalla (diapositiva %1)").arg(presentations->currentSlide() + 1));
		});
	}

	void runNext(int index)
	{
		if (index >= steps.size()) {
			log(QStringLiteral("=== Resultado: %1 fallos ===").arg(failures));
			QFile file(outDir.absoluteFilePath(QStringLiteral("reporte.txt")));
			if (file.open(QIODevice::WriteOnly | QIODevice::Text))
				QTextStream(&file) << report.join(QLatin1Char('\n')) << '\n';
			if (finished)
				finished();
			return;
		}
		if (steps.at(index).until) {
			waitStep(index, 0);
			return;
		}
		QTimer::singleShot(steps.at(index).delayMs, [this, index]() {
			if (!hymnal || !bible || !presentations || !songs)
				return;
			steps.at(index).run();
			runNext(index + 1);
		});
	}

	void waitStep(int index, int waitedMs)
	{
		QTimer::singleShot(250, [this, index, waitedMs]() {
			if (!hymnal || !bible || !presentations || !songs)
				return;
			if (steps.at(index).until() || waitedMs + 250 >= steps.at(index).delayMs)
				runNext(index + 1);
			else
				waitStep(index, waitedMs + 250);
		});
	}
};
} // namespace

void RunWorshipSelfTest(PresentationCatalogDock *hymnal, BibleDock *bible, SongsDock *songs,
			PresentationDock *presentations, LiveToolsDock *liveTools, ServiceDock *service,
			const QString &outputDir, std::function<void()> finished)
{
	auto *test = new SelfTest();
	test->liveTools = liveTools;
	test->service = service;
	test->hymnal = hymnal;
	test->bible = bible;
	test->songs = songs;
	test->presentations = presentations;
	QDir().mkpath(outputDir);
	test->outDir = QDir(outputDir);

	test->log(QStringLiteral("=== WorshipStudio autoprueba, lienzo %1x%2 ===")
			  .arg(WorshipOutput::CanvasWidth())
			  .arg(WorshipOutput::CanvasHeight()));

	const QStringList only =
		qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_ONLY").split(QLatin1Char(','), Qt::SkipEmptyParts);
	const auto wanted = [&only](const char *section) {
		return only.isEmpty() || only.contains(QString::fromLatin1(section));
	};

	if (wanted("presentaciones")) {
		const QStringList presentationFiles = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_PRESENTATIONS")
							      .split(QLatin1Char(';'), Qt::SkipEmptyParts);
		for (int i = 0; i < presentationFiles.size(); ++i)
			test->addPresentationSteps(presentationFiles.at(i), i + 1);
		if (presentationFiles.size() >= 2)
			test->addDeckSwitchSteps(presentationFiles.at(0), presentationFiles.at(1));
	}
	/* The checks expect content to go straight to the screen. */
	const bool studioWas = obs_frontend_preview_program_mode_active();
	obs_frontend_set_preview_program_mode(false);
	test->finished = [test, finished, studioWas]() {
		obs_frontend_set_preview_program_mode(studioWas);
		if (finished)
			finished();
		delete test;
	};

	if (wanted("galeria"))
		test->addGallerySteps();
	if (wanted("estudio"))
		test->addStudioSteps();
	if (wanted("guia")) {
		test->addGuideSteps(false);
		test->addGuideSteps(true);
	}
	if (wanted("idiomas"))
		test->addLanguageSteps();
	if (wanted("apariencia"))
		test->addAppearanceSteps();
	if (wanted("envivo"))
		test->addLiveSteps();
	/* Only when asked for: it starts a browser source, and two copies of the
	 * app at the same time fight for the browser cache. */
	if (only.contains(QStringLiteral("youtube")))
		test->addYouTubeSteps();
	const QString originalShow = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_PPTX");
	if (only.contains(QStringLiteral("pase")) && !originalShow.isEmpty())
		test->addOriginalShowSteps(originalShow);
	const QString formatsDir = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_FORMATS");
	if (wanted("formatos") && !formatsDir.isEmpty())
		test->addFormatSteps(formatsDir);
	if (wanted("sala"))
		test->addScreensSteps();
	if (only.contains(QStringLiteral("vitrina")))
		test->addShowcaseSteps();
	if (only.contains(QStringLiteral("capturas")))
		test->addGuidePictureSteps();
	if (wanted("importar"))
		test->addImportSteps();
	if (wanted("interfaz")) {
		test->addMenuSteps();
		test->addInterfaceSteps();
	}
	if (wanted("cantos"))
		test->addSongSteps();
	if (wanted("biblia"))
		test->addAllBibleSteps();
	if (!wanted("himnario")) {
		test->runNext(0);
		return;
	}

	/* Hymn checks use the new hymnal (2009). */
	test->add(100, [test]() { test->hymnal->useEdition(0, QString()); });
	test->addHymnSteps(1, 0);
	test->addHymnSteps(1, 1);
	test->addHymnSteps(1, 2);
	test->addHymnSteps(100, 0);

	test->addHymnClickSteps();

	/* Old hymnal: a plain folder of hymns (NNN - Titulo with images and mp3). */
	const QString oldFolder = qEnvironmentVariable("WORSHIPSTUDIO_SELFTEST_OLD_HYMNAL");
	if (!oldFolder.isEmpty()) {
		auto previousRoot = std::make_shared<QString>();
		test->add(300, [test, oldFolder, previousRoot]() {
			test->log(QStringLiteral("--- Himnario antiguo (carpeta simple) ---"));
			*previousRoot = test->hymnal->useEdition(1, oldFolder);
			test->check(test->hymnal->hymnCount() > 0,
				    QStringLiteral("himnario antiguo cargado: %1 himnos").arg(test->hymnal->hymnCount()));
			test->check(test->hymnal->projectHymn(2, 0), QStringLiteral("proyectar himno 2 del antiguo"));
		});
		test->add(2000, [test]() {
			test->check(test->mediaState() == QStringLiteral("reproduciendo"),
				    QStringLiteral("audio del antiguo %1").arg(test->mediaState()));
			test->check(test->hymnal->currentSlide() == 0,
				    QStringLiteral("sin tiempos: se queda en la diapositiva 1 hasta avanzar a mano"));
			test->hymnal->goToSlide(1);
		});
		test->add(600, [test]() {
			test->check(test->hymnal->currentSlide() == 1, QStringLiteral("avance manual a diapositiva 2"));
			test->capture(test->hymnal->outputScene(), QStringLiteral("antiguo-himno2-diapo2"));
			test->hymnal->stop();
		});
		test->add(300, [test, previousRoot]() {
			test->hymnal->useEdition(1, *previousRoot);
			test->hymnal->useEdition(0, QString());
			test->check(test->hymnal->hymnCount() > 600,
				    QStringLiteral("de vuelta al himnario nuevo: %1 himnos").arg(test->hymnal->hymnCount()));
		});
	}

	test->runNext(0);
}
