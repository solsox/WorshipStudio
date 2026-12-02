#pragma once

#include "OBSDock.hpp"

#include <obs.hpp>

#include <QHash>
#include <QIcon>
#include <QStringList>
#include <QVector>

#include <string>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTimer;

namespace WorshipDocument {
class Converter;
}

/* Projects PDF files, PowerPoint/Keynote/Impress presentations and sets of
 * images one slide at a time through a regular OBS scene. */
class PresentationDock : public OBSDock {
	Q_OBJECT

public:
	PresentationDock(const QString &objectName, const QString &title, QWidget *parent = nullptr);

	/* File of the presentation chosen in the list (for the service order). */
	QString selectedDeckKey() const;

	/* Used by the self test. */
	void openFiles(const QStringList &paths);
	bool isConverting() const;
	bool project();
	void goToSlide(int slide) { showSlide(slide); }
	void setBookMode(bool enabled);
	/* Used by the self test: "Pase original" with PowerPoint. */
	void setOriginalMode(bool enabled);
	bool isOriginalLive() const { return originalLive; }
	int currentSlide() const { return liveSlide; }
	int slideCount() const { return live ? (int)liveSlides.size() : (int)slides.size(); }
	QString deckError() const { return lastError; }
	obs_scene_t *outputScene() const { return scene; }

public slots:
	/* Shows what is selected inside the panel's "en vivo" scene, without
	 * changing the screen (dropped on the Sources panel). */
	bool useAsSource();
	void nextSlide();
	void previousSlide();
	void toggleHidden();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dropEvent(QDropEvent *event) override;

private slots:
	void onOpenClicked();
	void onRemoveClicked();
	void onDeckActivated(QListWidgetItem *item);
	void onSlideClicked(QListWidgetItem *item);
	void onThumbnailTick();

private:
	/* A presentation: one PDF (maybe converted from an office file) or a
	 * list of images. `key` identifies it in the recent list. */
	struct Deck {
		QString key;
		QString title;
		QString pdfPath;
		QStringList images;
		int pageCount = 0;
	};

	/* A projected slide: a page, or part of a tall page in book mode. */
	struct Slide {
		int page = 0;
		int part = 0;
		int parts = 1;
	};

	QListWidget *decksList = nullptr;
	QListWidget *slidesList = nullptr;
	QComboBox *fitCombo = nullptr;
	QCheckBox *bookCheck = nullptr;
	QCheckBox *originalCheck = nullptr;
	QLabel *liveLabel = nullptr;
	QLabel *statusLabel = nullptr;
	QTimer *thumbnailTimer = nullptr;
	WorshipDocument::Converter *converter = nullptr;

	/* `deck`/`slides`: the presentation selected in the list (thumbnails).
	 * `liveDeck`/`liveSlides`: the one on screen. Choosing another file does
	 * not touch what the congregation sees until it is started. */
	Deck deck;
	QVector<Slide> slides;
	Deck liveDeck;
	QVector<Slide> liveSlides;
	bool liveBook = false;
	int nextThumbnail = 0;
	int liveSlide = -1;
	bool live = false;
	bool hidden = false;
	/* The slide show is being played by PowerPoint and what is on screen is
	 * the capture of its window ("pase original"). */
	bool originalLive = false;
	QTimer *captureTimer = nullptr;
	int emptyTries = 0;
	QString lastError;

	OBSScene scene;
	QString outputSlot;
	OBSSource slideSource;

	void loadDeck(const QString &key);
	void setDeck(const Deck &newDeck);
	void rebuildSlides();
	void rebuildThumbnails();
	QImage renderSlide(const Deck &source, const QVector<Slide> &list, int index, const QSize &canvas,
			   bool book) const;
	QString renderedSlide(int index) const;
	bool selectedIsLive() const { return live && deck.key == liveDeck.key; }
	bool prepareOutput();
	std::string slideItemName() const;
	/* Capture of the PowerPoint window inside the panel's scene. */
	std::string captureItemName() const;
	bool projectOriginal();
	void attachCapture(int tries);
	void showOriginalSlide(int slide);
	void showSlide(int slide);
	void stopLive();
	void selectSlideRow(int slide);
	void updateControls();
	void updateLiveLabel();
	void publishLive();
	void setStatus(const QString &text, bool error = false);

	QStringList recentKeys() const;
	void rememberDeck(const QString &key);
	void rebuildDecksList();
	static QString titleFor(const QString &key);
};
