/* "Pase original" is only on macOS with PowerPoint; on the other systems the
 * panel keeps showing the slides as pictures. */
#include "SlideShowDriver.hpp"

namespace SlideShow {

bool Available(const QString &)
{
	return false;
}

QString EngineName()
{
	return QStringLiteral("PowerPoint");
}

bool Start(const QString &, QString *)
{
	return false;
}

bool Running()
{
	return false;
}

void Stop() {}

bool Next()
{
	return false;
}

bool CanPlayAnimations()
{
	return false;
}

bool Previous()
{
	return false;
}

bool GoTo(int)
{
	return false;
}

int Current()
{
	return 0;
}

int Count()
{
	return 0;
}

unsigned int WindowId()
{
	return 0;
}

bool CanCapture()
{
	return false;
}

void AskCapturePermission() {}

int TitleBarPoints()
{
	return 0;
}

int WindowPoints()
{
	return 0;
}

} // namespace SlideShow
