/******************************************************************************
    Copyright (C) 2026 by WorshipStudio Contributors

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#include "BackgroundLibrary.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>

namespace {
QString bundledDir;
QHash<QString, QIcon> thumbnailCache;

const QStringList ImageSuffixes = {QStringLiteral("png"),  QStringLiteral("jpg"),  QStringLiteral("jpeg"),
				   QStringLiteral("webp"), QStringLiteral("bmp"),  QStringLiteral("gif"),
				   QStringLiteral("tif"),  QStringLiteral("tiff"), QStringLiteral("heic"),
				   QStringLiteral("heif"), QStringLiteral("avif"), QStringLiteral("tga"),
				   QStringLiteral("psd"),  QStringLiteral("jxl")};
const QStringList VideoSuffixes = {QStringLiteral("mp4"),  QStringLiteral("mov"),  QStringLiteral("m4v"),
				   QStringLiteral("mkv"),  QStringLiteral("webm"), QStringLiteral("avi"),
				   QStringLiteral("wmv"),  QStringLiteral("mpg"),  QStringLiteral("mpeg"),
				   QStringLiteral("flv"),  QStringLiteral("ts"),   QStringLiteral("m2ts"),
				   QStringLiteral("mts"),  QStringLiteral("3gp"),  QStringLiteral("ogv"),
				   QStringLiteral("vob"),  QStringLiteral("divx")};
/* Sound with no picture: it also goes through the media source. */
const QStringList AudioSuffixes = {QStringLiteral("mp3"), QStringLiteral("m4a"),  QStringLiteral("aac"),
				   QStringLiteral("wav"), QStringLiteral("flac"), QStringLiteral("ogg"),
				   QStringLiteral("oga"), QStringLiteral("opus"), QStringLiteral("wma"),
				   QStringLiteral("aif"), QStringLiteral("aiff"), QStringLiteral("caf")};

/* A .webp or a .gif can be a still picture or a little movie. Asking the
 * file itself is the only way to know; as a still it came out black. */
bool animatedImage(const QString &path)
{
	static QHash<QString, bool> seen;
	const auto cached = seen.constFind(path);
	if (cached != seen.constEnd())
		return cached.value();
	QImageReader reader(path);
	const bool animated = reader.supportsAnimation() && reader.imageCount() > 1;
	seen.insert(path, animated);
	return animated;
}

QString displayName(const QFileInfo &info)
{
	QString name = info.completeBaseName();
	name.replace(QLatin1Char('-'), QLatin1Char(' ')).replace(QLatin1Char('_'), QLatin1Char(' '));
	return name.left(1).toUpper() + name.mid(1);
}

void collect(const QString &directory, bool bundled, bool includeVideos, QVector<BackgroundLibrary::Item> &items)
{
	if (directory.isEmpty())
		return;
	const QFileInfoList files = QDir(directory).entryInfoList(QDir::Files, QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &info : files) {
		const QString suffix = info.suffix().toLower();
		const bool image = ImageSuffixes.contains(suffix);
		if (!image && !VideoSuffixes.contains(suffix) && !AudioSuffixes.contains(suffix))
			continue;
		const bool video = BackgroundLibrary::IsVideo(info.absoluteFilePath());
		if (video && !includeVideos)
			continue;
		items.push_back({info.absoluteFilePath(), displayName(info), video, bundled});
	}
}

/* Same content -> same file, so adding twice does not duplicate. */
QString fileHash(const QString &path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return {};
	QCryptographicHash hash(QCryptographicHash::Sha1);
	hash.addData(file.read(4 * 1024 * 1024));
	hash.addData(QByteArray::number(file.size()));
	return QString::fromLatin1(hash.result().toHex().left(8));
}
} // namespace

void BackgroundLibrary::SetBundledDir(const QString &directory)
{
	bundledDir = directory;
}

QString BackgroundLibrary::UserDir()
{
	const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	const QString path = QDir(base).absoluteFilePath(QStringLiteral("WorshipStudio/fondos"));
	QDir().mkpath(path);
	return path;
}

QVector<BackgroundLibrary::Item> BackgroundLibrary::Items(bool includeVideos)
{
	QVector<Item> items;
	collect(UserDir(), false, includeVideos, items);
	collect(bundledDir, true, includeVideos, items);
	return items;
}

/* Whether it has to be played instead of shown as a picture: a video, a
 * sound, or an image that is really a little movie (webp or gif animado). */
bool BackgroundLibrary::IsVideo(const QString &path)
{
	const QString suffix = QFileInfo(path).suffix().toLower();
	if (VideoSuffixes.contains(suffix) || AudioSuffixes.contains(suffix))
		return true;
	return ImageSuffixes.contains(suffix) && animatedImage(path);
}

/* Sound with no picture. */
bool BackgroundLibrary::IsAudio(const QString &path)
{
	return AudioSuffixes.contains(QFileInfo(path).suffix().toLower());
}

QStringList BackgroundLibrary::Add(const QStringList &files)
{
	QStringList added;
	const QDir dir(UserDir());
	for (const QString &file : files) {
		const QFileInfo info(file);
		if (!info.isFile())
			continue;
		/* Already in the library (or a bundled one): use it as is. */
		if (info.absolutePath() == dir.absolutePath() ||
		    (!bundledDir.isEmpty() && info.absolutePath() == QDir(bundledDir).absolutePath())) {
			added << info.absoluteFilePath();
			continue;
		}
		const QString target = dir.absoluteFilePath(
			QStringLiteral("%1-%2.%3").arg(info.completeBaseName(), fileHash(file), info.suffix().toLower()));
		if (QFileInfo::exists(target) || QFile::copy(file, target))
			added << target;
	}
	return added;
}

QString BackgroundLibrary::ImageFilter()
{
	QStringList patterns;
	for (const QString &suffix : ImageSuffixes)
		patterns << QStringLiteral("*.") + suffix;
	return QFileDialog::tr("Imágenes (%1)").arg(patterns.join(QLatin1Char(' ')));
}

QString BackgroundLibrary::VideoFilter()
{
	QStringList patterns;
	for (const QString &suffix : VideoSuffixes)
		patterns << QStringLiteral("*.") + suffix;
	return QFileDialog::tr("Videos (%1)").arg(patterns.join(QLatin1Char(' ')));
}

QStringList BackgroundLibrary::AddWithDialog(QWidget *parent, bool allowVideos)
{
	QString filter = ImageFilter();
	if (allowVideos) {
		QStringList all;
		for (const QString &suffix : ImageSuffixes + VideoSuffixes + AudioSuffixes)
			all << QStringLiteral("*.") + suffix;
		filter = QFileDialog::tr("Imágenes, videos y sonidos (%1)").arg(all.join(QLatin1Char(' '))) +
			 QStringLiteral(";;") + ImageFilter() + QStringLiteral(";;") + VideoFilter() +
			 QStringLiteral(";;") + QFileDialog::tr("Todos los archivos (*)");
	}
	const QStringList files = QFileDialog::getOpenFileNames(
		parent, QFileDialog::tr("Agregar fondos (podés elegir varios)"), QDir::homePath(), filter);
	return Add(files);
}

QIcon BackgroundLibrary::Thumbnail(const QString &path)
{
	const auto cached = thumbnailCache.constFind(path);
	if (cached != thumbnailCache.constEnd())
		return cached.value();

	QPixmap pixmap(96, 54);
	pixmap.fill(QColor(0x22, 0x22, 0x2a));
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	/* Bundled videos have a still in "miniaturas"; others get a play mark. */
	const QString still = QFileInfo(path).dir().absoluteFilePath(QStringLiteral("miniaturas/%1.jpg").arg(QFileInfo(path).completeBaseName()));
	if (IsVideo(path) && QFileInfo::exists(still)) {
		const QImage image = QImage(still).scaled(96, 54, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
		painter.drawImage(QPoint((96 - image.width()) / 2, (54 - image.height()) / 2), image);
		QPainterPath play;
		play.moveTo(80, 42);
		play.lineTo(90, 47);
		play.lineTo(80, 52);
		play.closeSubpath();
		painter.fillPath(play, QColor(255, 255, 255, 230));
	} else if (IsAudio(path)) {
		QFont font = painter.font();
		font.setPointSize(26);
		painter.setFont(font);
		painter.setPen(QColor(255, 255, 255, 220));
		painter.drawText(QRect(0, 0, 96, 54), Qt::AlignCenter, QStringLiteral("♪"));
	} else if (IsVideo(path)) {
		/* An animated webp or gif can show its first frame. */
		QImageReader reader(path);
		reader.setAutoTransform(true);
		const QSize size = reader.size();
		if (size.isValid())
			reader.setScaledSize(size.scaled(96, 54, Qt::KeepAspectRatioByExpanding));
		const QImage image = reader.read();
		if (!image.isNull())
			painter.drawImage(QPoint((96 - image.width()) / 2, (54 - image.height()) / 2), image);
		QPainterPath play;
		play.moveTo(40, 15);
		play.lineTo(62, 27);
		play.lineTo(40, 39);
		play.closeSubpath();
		painter.fillPath(play, QColor(255, 255, 255, 220));
	} else {
		QImageReader reader(path);
		reader.setAutoTransform(true);
		const QSize size = reader.size();
		if (size.isValid())
			reader.setScaledSize(size.scaled(96, 54, Qt::KeepAspectRatioByExpanding));
		const QImage image = reader.read();
		if (!image.isNull())
			painter.drawImage(QPoint((96 - image.width()) / 2, (54 - image.height()) / 2), image);
	}
	painter.end();

	const QIcon icon(pixmap);
	thumbnailCache.insert(path, icon);
	return icon;
}
