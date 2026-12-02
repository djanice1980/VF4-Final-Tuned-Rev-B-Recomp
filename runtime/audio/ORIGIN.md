# The music decoders

The player's own music (docs/design.md section 134) is read as WAV by SDL
itself, and as Ogg Vorbis and MP3 by two single-file decoders whose source is
here as it was published, so the builder compiles them with the game and
nothing is downloaded for them.

- `stb_vorbis.c`: Sean Barrett's Ogg Vorbis decoder, version 1.25. From
  https://github.com/nothings/stb (the file as of commit
  033efa1bcb750136ac98e997d53833b758e0089b, fetched 2026-12-02; sha256
  97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764). Public
  domain or the MIT License, at the user's choice (the end of the file);
  this project takes it as public domain.
- `dr_mp3.h`: David Reid's MP3 decoder (on minimp3), the development file
  marked 0.7.5. From https://github.com/mackron/dr_libs (the file as of commit
  7f032b984ae5dd3ab8a58721375aca9200f91965, fetched 2026-12-02; sha256
  bd539c0cafee96a73b6075607aa3caae375ca1eda7eeb8479b87b33b16212570). Public
  domain or MIT No Attribution, at the user's choice (the end of the file);
  this project takes it as public domain.

Neither file is changed. `decoders.c` is this project's: it compiles the
two, with their file reading left out (the game hands them a file's bytes).

What uses them: runtime/host/music.c.
