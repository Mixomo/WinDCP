// Short notification sounds, synthesised in memory (no sound files). One per kind of event.
#pragma once

enum class Cue { Message, Tip, Warning, Error, Done, Paused, Resumed, Aborted, Failed, Count };

// Plays on the default Windows output without waiting. A sound already playing is cut only by one that matters as much
// or more, so a message never covers an error.
void PlayCue(Cue cue);
