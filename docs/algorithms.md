# How offbeat picks and orders songs

Everything here runs on your computer or phone, from your own library and your own plays. Nothing is sent
anywhere. Every method is a known one, described in public by streaming services or in papers; this page says
what offbeat does, why, and where the idea comes from. The code is `src/recommend/recommend.cpp`,
`src/app/controller.cpp` (loudness) and, on the phone, `PlayQueue.kt` and `PlayStats.kt`.

## Balanced shuffle

A plain random shuffle (Fisher–Yates) is fair, but fair randomness clumps: three songs by one artist in a row
happen often, and people hear that as "not random". Spotify described the fix in 2014 (Lukáš Poláček, "How
to shuffle songs?", Spotify engineering blog), after an idea from dithering in image printing:

1. Group the songs by artist.
2. Inside each artist, order its songs the same way by album, so that one album's songs are spread through
   that artist's places; songs of one album are in random order.
3. An artist with k songs gets the places (j + s ± jitter) / k for j = 0 … k−1, where s is one random start
   between 0 and 1 for that artist and the jitter is up to a tenth of the spacing either way.
4. Sort every song by its place. A song without an artist tag is a group of its own.

That is a permutation, the same seed gives the same order, and it takes O(n log n). The desktop and the phone
do the same steps (`spread` in recommend.cpp, `PlayQueue.balanced`); their random numbers differ, so the same
seed does not give the same list on both.

After that:

- **Desktop** walks the spread order and, at each step, takes the best of the next 8 songs: not the artist
  just played, not the same album as the last few, a smooth step in sound from the song before, and a small
  cost for going further ahead so the spread is kept. A song passed over 8 times goes next. An artist with
  more than half of what is left must come now, or it would clump at the end. O(n) steps of 8.
- **Phone** has no sound measurements, so it only swaps a song that follows one by the same artist with a
  nearby one (up to 32 places ahead) that fits between its neighbours.

Measured on a made-up library of 2,000 songs where artist k has about 120 / (k + 1) songs, averaged over 20
seeds: for each artist, the smallest gap between two of its songs divided by the gap a perfectly even spread
would give (1 is perfect). Fisher–Yates scores 0.22, offbeat's old smart shuffle 0.23, the balanced shuffle
0.87. The phone test (300 songs, 40 artists) checks the same, at least twice Fisher–Yates.

## Taste from what you play (implicit feedback)

You never rate songs, so taste comes from what you do (Hu, Koren and Volinsky, "Collaborative Filtering for
Implicit Feedback Datasets", 2008; Spotify and others count a stream only after 30 seconds):

- Played to the end: +1. Picked by you rather than by autoplay or a mix: +0.5 more.
- Played again by choice within a day of finishing it: +0.5 more, the strongest yes there is.
- Skipped within 30 seconds, or before 30 % of the song: −1. Skipped before 70 %: −0.3. Later: +0.3.
- Stopped (quit, queue cleared): nothing, it says nothing about the song.
- A heart: +4, and it does not fade.

Every play fades with a half-life of 30 days, so that taste can change, but a tenth of it stays for good, so
that last year's favourite is not treated as unknown. A song's taste is its own yes and no, smoothed towards
what is expected of it from the same artist and from the 200 songs whose taste is clearest and that sound
like it, so that a song you never played still gets a guess.

Measured: a song finished 10 times 300 days ago and skipped 3 times this week went from 0.53 (old fading,
half-life 180 days) to 0.36; one finished 10 times 300 days ago and not since stays liked at 0.66.

The phone keeps a lighter version for Home's "Most played": each play counts 1 when finished, ½ when at least
30 seconds were heard, 0 when skipped sooner, and the score halves every 30 days. `plays.txt` gained a fourth
field for it; an old file is read with the score equal to the count.

## Songs you play together (session co-occurrence)

Big services learn "people who played A next played B" from millions of listeners (item-to-item collaborative
filtering: Linden, Smith and York, "Amazon.com recommendations", 2003; playlist and session co-occurrence at
Spotify). offbeat has one listener, but your own habits still say a lot: two songs you often play in one
sitting go together, even when they sound nothing alike.

- A session ends after a gap of 30 minutes or more.
- Plays skipped within 30 seconds and stopped plays are left out.
- Each play pairs with the next three in its session, weighted 1, ½ and ⅓.
- The strength of a pair is its positive pointwise mutual information (how much more often they meet than
  chance would say; Church and Hanks, 1990), shrunk while the pair is rare: (1 − e^−PMI) · w / (w + 1).
- Each song keeps its 20 strongest partners.

Radio, autoplay and "similar" blend it in as `sound + together · (1 − sound)`: with no history the sound and
tag likeness is used alone (cold start), and a strong pair can lift an unlike-sounding song to the top. The
reason then reads "you often play it with …". It is built from scratch with the recommender, in O(plays)
time (the last 100,000 plays), with memory for the pair counts while building and at most 20 partners per
song after.

Measured: a song played right after Song 1 in 12 sessions, but sounding unlike it, comes first in Song 1's
radio for 6 of 10 seeds and always in the top 6; with no history it is never in the top 10.

## Familiar, rare or new: a bandit for autoplay and mixes

Always playing what is known to work gets stuck in a loop; always trying new things annoys. This is the
explore–exploit trade-off, and Thompson sampling is a standard answer for it (Thompson, 1933; Chapelle and Li,
"An Empirical Evaluation of Thompson Sampling", 2011; Spotify's BaRT home ranking is a bandit too).

offbeat has three arms: favourites (heard three times or more and liked more than not), rare (heard, but not a
favourite) and new (never heard). Each arm counts, with the same 30-day fading, how the songs that autoplay and
the mixes picked from it went: finished is a success, skipped within 30 seconds a failure. At every step of a
radio, autoplay list or mix, it draws a likely success rate for each arm from its Beta(1 + successes,
1 + failures) and leans towards the arm with the best draw (+0.15 for its songs, only for songs that are not
disliked). An arm with little evidence draws widely, so it still gets tried; one that keeps being skipped
fades. This replaces the old fixed "one step in five goes to something hardly played".

Measured: with sixty songs that autoplay brought for the first time and that were all finished, new songs
made 293 of 300 radio picks over 10 seeds; with the same sixty plays picked by hand (no evidence about
autoplay), 203.

## Variety in mixes

Each list is built one song at a time, a form of maximal marginal relevance (Carbonell and Goldstein, 1998):
the score of a candidate goes down with how alike it is to the last four songs and when its artist was among
the last five, and its step from the song before counts, so tempo and energy move smoothly (a greedy
nearest-neighbour path). A pool may not be filled by one artist while others are there. An extra penalty for
every song an artist already has in the mix was tried and left out: in the test library it changed nothing
(19 of 25 stayed with one artist, because that sound group has hardly any other artist) and, made stronger,
pulled radio away from the sound that was playing.

## Even loudness

Each song's integrated loudness is measured as in ITU-R BS.1770 / EBU R128 (K-weighting, 400 ms blocks,
absolute gate at −70 LUFS and relative gate 10 LU below), and its sample peak. Playback brings every song to
−16 LUFS, the level Apple uses for Sound Check; a quiet song is raised by at most 12 dB.

- A boost stops 1 dB below full scale (EBU R128's −1 dBTP), because a sample peak misses the peaks between
  samples; a song is never turned down only because of its peak. The player's limiter catches what is left.
- An album played in its order gets one gain for the whole album (ReplayGain 2.0's album gain), so its quiet
  songs stay quiet next to its loud ones: the album's loudness is the length-weighted power mean of its songs,
  its peak the highest of theirs. Shuffled songs, or an album song between songs of other albums, get their
  own gain.
- Not done: measuring the true peak with 4× oversampling, which would mean analysing every song again.

## Not done

A morning-versus-evening boost for Home mixes: the mixes are meant to stay the same for a whole day, and one
listener's hours are too few to learn from without making the mixes jump.
