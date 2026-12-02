#pragma once

#include <QString>

/* "Pase original": the presentation is moved by the program that made it
 * (PowerPoint), and WorshipStudio captures its window. That way the
 * animations and the transitions of the file are seen exactly as they were
 * made, with every toy: elements that come in one by one, lines that draw
 * themselves, wipes, and whatever PowerPoint knows how to do.
 *
 * Only on macOS with Microsoft PowerPoint installed; elsewhere the panel
 * keeps showing the slides as pictures. */
namespace SlideShow {

/* Whether this computer can play this file this way. */
bool Available(const QString &path);

/* Name of the program that would play it ("PowerPoint"), for the texts. */
QString EngineName();

/* Opens the file and starts the slide show inside a window. The reason is
 * left in `problem` when it cannot (no permission, file refused...). */
bool Start(const QString &path, QString *problem);
bool Running();
/* Ends the show and closes the file without saving. */
void Stop();

bool Next();
/* Whether the animations inside a slide can be played step by step (needs
 * the Accesibilidad permission); without it, each step jumps a whole slide. */
bool CanPlayAnimations();
bool Previous();
bool GoTo(int slide); /* 1 is the first slide */

int Current(); /* 1-based; 0 when it cannot be asked */
int Count();

/* Window of the show, to capture it as a source (0 while there is none). */
unsigned int WindowId();

/* Whether macOS already lets WorshipStudio record the screen: without that
 * permission the capture of the window comes out empty and the system keeps
 * asking, so better not even to try. */
bool CanCapture();
/* Asks for it once (opens the system dialog). */
void AskCapturePermission();

/* The window has a title bar that must not reach the screen: how tall it is
 * and how tall the whole window is, both in points (0 until the window is
 * found). WindowId() has to be called first. */
int TitleBarPoints();
int WindowPoints();

} // namespace SlideShow
