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

#include "SlideShowDriver.hpp"

#include <util/base.h>

#include <QCoreApplication>
#include <QFileInfo>
#include <QRect>
#include <QStringList>

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

namespace {

NSString *const PowerPointBundle = @"com.microsoft.Powerpoint";
NSString *const PowerPointOwner = @"Microsoft PowerPoint";

QString runningFile;
/* Alto de la barra de título de la ventana del pase y alto total, en puntos:
 * con eso se recorta la barra para que no salga en pantalla. */
int titleBarPoints = 0;
int windowPoints = 0;

bool powerPointInstalled()
{
	NSURL *url = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:PowerPointBundle];
	return url != nil;
}

pid_t powerPointPid()
{
	NSArray<NSRunningApplication *> *running =
		[NSRunningApplication runningApplicationsWithBundleIdentifier:PowerPointBundle];
	return running.count ? running.firstObject.processIdentifier : 0;
}

/* Sends a key straight to PowerPoint, without taking the keyboard away from
 * WorshipStudio. This is how the animations inside a slide play one step at
 * a time, exactly like a person pressing the arrow; "go to next slide" of
 * the script jumps over them. Needs the Accesibilidad permission. */
bool postKey(CGKeyCode key)
{
	const pid_t pid = powerPointPid();
	if (!pid || !AXIsProcessTrusted())
		return false;
	CGEventRef down = CGEventCreateKeyboardEvent(nullptr, key, true);
	CGEventRef up = CGEventCreateKeyboardEvent(nullptr, key, false);
	if (!down || !up) {
		if (down)
			CFRelease(down);
		if (up)
			CFRelease(up);
		return false;
	}
	CGEventPostToPid(pid, down);
	CGEventPostToPid(pid, up);
	CFRelease(down);
	CFRelease(up);
	return true;
}

/* Runs a script in PowerPoint. Returns the answer as text ("" on failure);
 * `problem` gets the message of the system (no permission, for example). */
QString tell(NSString *body, QString *problem = nullptr)
{
	NSString *source = [NSString stringWithFormat:@"tell application id \"%@\"\n%@\nend tell", PowerPointBundle,
						      body];
	NSDictionary *error = nil;
	NSAppleScript *script = [[NSAppleScript alloc] initWithSource:source];
	NSAppleEventDescriptor *answer = [script executeAndReturnError:&error];
	if (error) {
		NSString *message = error[NSAppleScriptErrorBriefMessage] ?: error[NSAppleScriptErrorMessage];
		const QString text = message ? QString::fromNSString(message) : QStringLiteral("?");
		blog(LOG_WARNING, "[WorshipStudio] PowerPoint: %s", text.toUtf8().constData());
		if (problem)
			*problem = text;
		return {};
	}
	NSString *value = [answer stringValue];
	return value ? QString::fromNSString(value) : QString();
}

int tellNumber(NSString *body)
{
	const QString answer = tell(body);
	bool ok = false;
	const int value = answer.toInt(&ok);
	return ok ? value : 0;
}

} // namespace

namespace SlideShow {

QString EngineName()
{
	return QStringLiteral("PowerPoint");
}

bool Available(const QString &path)
{
	static const QStringList suffixes{QStringLiteral("pptx"), QStringLiteral("ppt"), QStringLiteral("pptm"),
					  QStringLiteral("ppsx"), QStringLiteral("pps")};
	if (!suffixes.contains(QFileInfo(path).suffix().toLower()))
		return false;
	return powerPointInstalled();
}

bool Start(const QString &path, QString *problem)
{
	if (!Available(path)) {
		if (problem)
			*problem = QCoreApplication::translate(
				"SlideShow", "Para el pase original hace falta PowerPoint instalado en esta computadora.");
		return false;
	}
	Stop();
	/* Puede haber quedado un pase abierto de antes (de otra sesión incluso):
	 * si no se cierra, "run slide show" no hace nada y se captura el viejo. */
	tell(@"try\n"
	      "exit slide show (slide show view of slide show window 1)\n"
	      "end try\n"
	      "return \"ok\"");

	/* La ruta va dentro de un guion: las comillas y las barras hay que
	 * escaparlas o el guion se rompe con segun que nombre de archivo. */
	QString escaped = path;
	escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
	escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
	NSString *file = [NSString stringWithUTF8String:escaped.toUtf8().constData()];
	/* In a window: full screen would cover WorshipStudio and the operator
	 * could not work. What the congregation sees is the capture. */
	NSString *body = [NSString stringWithFormat:@"activate\n"
						     "open POSIX file \"%@\"\n"
						     "set p to active presentation\n"
						     "set show type of slide show settings of p to slide show type window\n"
						     "run slide show slide show settings of p\n"
						     "return \"ok\"",
						    file];
	QString trouble;
	const QString answer = tell(body, &trouble);
	if (answer != QStringLiteral("ok")) {
		if (problem) {
			*problem = trouble.contains(QStringLiteral("1743")) ||
						   trouble.contains(QStringLiteral("Not authorized"), Qt::CaseInsensitive)
					   ? QCoreApplication::translate(
						     "SlideShow",
						     "WorshipStudio necesita permiso para manejar PowerPoint. Ve a Ajustes "
						     "del sistema → Privacidad y seguridad → Automatización y activa "
						     "PowerPoint dentro de WorshipStudio.")
					   : trouble;
		}
		return false;
	}
	/* PowerPoint ya hizo su trabajo: WorshipStudio vuelve al frente y el
	 * pase se queda detras, sin estorbar al operador. Las teclas se le
	 * mandan igual aunque no este adelante. */
	[NSApp activateIgnoringOtherApps:YES];

	runningFile = path;
	/* Que de verdad haya arrancado: si PowerPoint no abrio el pase (un
	 * archivo que no le gusta, por ejemplo), mejor decirlo que dejar una
	 * captura vacia en pantalla. */
	if (tell(@"return (count of slide show windows) as text") == QStringLiteral("0")) {
		runningFile.clear();
		if (problem)
			*problem = QCoreApplication::translate(
				"SlideShow", "PowerPoint abrio el archivo pero no arranco el pase. Probalo una vez a mano "
					     "en PowerPoint y volve a intentarlo.");
		return false;
	}
	return true;
}

bool Running()
{
	return !runningFile.isEmpty();
}

void Stop()
{
	if (runningFile.isEmpty())
		return;
	runningFile.clear();
	tell(@"try\n"
	      "exit slide show (slide show view of slide show window 1)\n"
	      "end try\n"
	      "try\n"
	      "close active presentation saving no\n"
	      "end try\n"
	      "return \"ok\"");
}

/* Right arrow: 124. Left arrow: 123. */
bool Next()
{
	if (!Running())
		return false;
	if (postKey(124))
		return true;
	/* Without the permission it still works, jumping whole slides. */
	return tell(@"go to next slide (slide show view of slide show window 1)\nreturn \"ok\"") ==
	       QStringLiteral("ok");
}

bool Previous()
{
	if (!Running())
		return false;
	if (postKey(123))
		return true;
	return tell(@"go to previous slide (slide show view of slide show window 1)\nreturn \"ok\"") ==
	       QStringLiteral("ok");
}

/* Whether the animations inside a slide can be played one step at a time. */
bool CanPlayAnimations()
{
	return AXIsProcessTrusted();
}

bool GoTo(int slide)
{
	if (!Running() || slide < 1)
		return false;
	NSString *body = [NSString stringWithFormat:@"go to slide (slide show view of slide show window 1) number %d\n"
						     "return \"ok\"",
						    slide];
	return tell(body) == QStringLiteral("ok");
}

int Current()
{
	if (!Running())
		return 0;
	return tellNumber(@"return slide index of slide of slide show view of slide show window 1 as text");
}

int Count()
{
	if (!Running())
		return 0;
	return tellNumber(@"return (count of slides of active presentation) as text");
}

/* The window of the show, told apart from the editing window by its place
 * and size: PowerPoint hands out those, but not window numbers. */
unsigned int WindowId()
{
	if (!Running())
		return 0;
	const QString place = tell(@"set w to slide show window 1\n"
				    "return ((left position of w as integer) as text) & \",\" & "
				    "((top of w as integer) as text) & \",\" & "
				    "((width of w as integer) as text) & \",\" & "
				    "((height of w as integer) as text)");
	titleBarPoints = 0;
	windowPoints = 0;
	const QStringList parts = place.split(QLatin1Char(','));
	if (parts.size() != 4)
		return 0;
	const QRect wanted(parts.at(0).trimmed().toInt(), parts.at(1).trimmed().toInt(),
			   parts.at(2).trimmed().toInt(), parts.at(3).trimmed().toInt());
	if (wanted.width() < 50 || wanted.height() < 50)
		return 0;
	CFArrayRef windows = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
							kCGNullWindowID);
	if (!windows)
		return 0;

	unsigned int best = 0;
	int bestDistance = 40; /* a few points of play, no more */
	for (NSDictionary *window in (__bridge NSArray *)windows) {
		NSString *owner = window[(id)kCGWindowOwnerName];
		if (![owner isEqualToString:PowerPointOwner])
			continue;
		NSNumber *layer = window[(id)kCGWindowLayer];
		if (layer.intValue != 0)
			continue;
		CGRect bounds = CGRectZero;
		CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(id)kCGWindowBounds], &bounds);
		const int distance = qAbs((int)bounds.size.width - wanted.width()) +
				     qAbs((int)bounds.size.height - wanted.height()) +
				     qAbs((int)bounds.origin.x - wanted.x()) + qAbs((int)bounds.origin.y - wanted.y());
		if (distance < bestDistance) {
			bestDistance = distance;
			best = [window[(id)kCGWindowNumber] unsignedIntValue];
			/* La barra de título de la ventana del pase: macOS la hace de
			 * 28 puntos y entra dentro de lo que se captura. */
			windowPoints = (int)bounds.size.height;
			titleBarPoints = qBound(28, windowPoints - wanted.height(), 60);
		}
	}
	CFRelease(windows);
	return best;
}

bool CanCapture()
{
	return CGPreflightScreenCaptureAccess();
}

void AskCapturePermission()
{
	CGRequestScreenCaptureAccess();
}

int TitleBarPoints()
{
	return titleBarPoints;
}

int WindowPoints()
{
	return windowPoints;
}

} // namespace SlideShow
