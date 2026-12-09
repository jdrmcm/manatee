# Demo library

Store screenshots and trailers must not show films or shows we have no
right to show. The demo library holds only Blender open movies (Creative
Commons Attribution) and films and episodes in the public domain in the
United States, served by a Jellyfin server in a container.

```sh
tools/demo-library.sh fetch     # 7.0 GB into ~/manatee-demo/media
tools/demo-library.sh start     # Jellyfin on 127.0.0.1:8096, user demo, password demo
tools/demo-library.sh fixup     # once the scan is done (see Artwork)
tools/demo-library.sh session   # ~/manatee-demo/dev-session.json for --dev-session
tools/demo-library.sh stop
```

The container is the `jellyfin/jellyfin:10.10.7` image under Docker or
Podman. The session file has a device id of its own, so the script
signing in again does not end it.

`DEMO` moves the folder, `PORT` the port. The first `start` runs
Jellyfin's setup, adds a Movies and a Shows library and starts a scan;
Jellyfin fetches titles, posters, backdrops, logos and cast from TMDb as
usual. The container keeps its data in `~/manatee-demo/jellyfin/`, so
`start` after `stop` comes back as it was. The downloads are data only:
nothing in that folder is run, and zip archives are read with `unzip -p`.

TMDb matched every title by its folder name except Spring, which matched
Spring Breakers; its folder carries `[tmdbid-593048]` to fix that.
TMDb gives Sprite Fright the year 2024; it came out in 2021.

## Titles

### Blender open movies

Each is under a Creative Commons Attribution licence. The store page must
credit them; the credit line is Blender's own.

| Title | Source | Licence | Credit |
|---|---|---|---|
| Sintel (2010) | https://download.blender.org/durian/movies/Sintel.2010.1080p.mkv | CC BY 3.0 | © copyright Blender Foundation, durian.blender.org |
| Tears of Steel (2012) | https://download.blender.org/demo/movies/ToS/tears_of_steel_1080p.mov.zip | CC BY 3.0 | (CC) Blender Foundation, mango.blender.org |
| Big Buck Bunny (2008) | https://download.blender.org/peach/bigbuckbunny_movies/big_buck_bunny_1080p_h264.mov.zip | CC BY 3.0 | (c) copyright 2008, Blender Foundation, www.bigbuckbunny.org |
| Elephants Dream (2006) | https://download.blender.org/ED/elephantsdream-1024-h264-st-aac.mov | CC BY 2.5 | (c) copyright 2006, Blender Foundation, Netherlands Media Art Institute, www.elephantsdream.org |
| Cosmos Laundromat (2015) | https://archive.org/details/CosmosLaundromatFirstCycle | CC BY 4.0 | (CC) Blender Foundation, gooseberry.blender.org |
| Spring (2019) | https://archive.org/details/spring_blenderopenmovie | CC BY 4.0 (studio.blender.org/films/spring) | (CC) Blender Foundation, studio.blender.org |
| Sprite Fright (2021) | https://archive.org/details/sprite-fright-2021 | Creative Commons Attribution (studio.blender.org/films/sprite-fright) | (CC) Blender Foundation, studio.blender.org |
| Coffee Run (2020) | https://archive.org/details/coffee-run | CC BY 4.0 (studio.blender.org/films/coffee-run/pages/licensing) | (CC) Blender Foundation, studio.blender.org |

The Internet Archive copies are uploads by others of Blender's release
(Spring's is a 1080p copy of Blender's own upload; Coffee Run's is
1280x536). The licence is Blender's, whatever the upload page says.
Sprite Fright's page names "Creative Commons Attribution 1.0", likely a
slip for 4.0; check with Blender Studio before quoting a version.

### Public-domain films

| Title | Source | Basis |
|---|---|---|
| Night of the Living Dead (1968) | https://archive.org/details/night-of-the-living-dead-1968-english | Released in 1968 without a copyright notice on the prints, so in the public domain from release under the 1909 Act. |
| Nosferatu (1922) | https://archive.org/details/Nosferatu1922 | Published 1922; US copyright in works published before 1931 has expired. |
| The General (1926) | https://archive.org/details/TheGeneral1926 | Published 1926; as above. |
| The Immigrant (1917) | https://archive.org/details/CharlieChaplinTheImmigrant1917HD | Charlie Chaplin's Mutual short, published 1917; as above. |
| His Girl Friday (1940) | https://archive.org/details/his_girl_friday | Copyright registered in 1940 and not renewed in its 28th year, so it lapsed in 1968. The play it adapts (The Front Page, 1928) is itself out of copyright. |

Doubts:

- Silent films on the Archive often carry a music track added much later,
  which may have its own copyright. Stills are fine; keep their sound out
  of trailers.
- Restorations can add new intertitles or tinting with their own claim.
  The copies above are old transfers, not restorations.

### Public-domain series: The Beverly Hillbillies

Season 1 (aired September 1962 to June 1963), episodes 1, 2, 3, 4, 5 and
7, from https://archive.org/details/TheBeverlyHillbillies:

- S01E01 The Clampetts Strike Oil
- S01E02 Getting Settled
- S01E03 Meanwhile, Back at the Cabin
- S01E04 The Clampetts Meet Mrs. Drysdale
- S01E05 Jed Buys Stock
- S01E07 The Servants

Basis: works published in 1962 and 1963 needed a renewal in their 28th
year (1990 or 1991) to stay in copyright. The Copyright Office's online
records (renewals from 1978 on) show Filmways renewing Beverly Hillbillies
episodes only from February 1992, for 1964 episodes, and nothing for any
of the titles above. That matches the usual account that the 36 season 1
episodes and the first 19 of season 2 lapsed. Searches used:
publicrecords.copyright.gov for "Beverly Hillbillies", "Filmways TV
Productions" and each episode title.

Doubts:

- The theme song (The Ballad of Jed Clampett) and some music cues were
  registered and renewed separately (Hen-Ten Corporation renewed cues
  named "Elly May", "Miss Hathaway" and "Ozark theme" in 1990). The
  pictures are free to show; keep the sound out of trailers.
- The series name may be a trademark. Showing the show page in a
  screenshot of a media player is not using it as a mark, but avoid it in
  capsule art.

### Left out

- Agent 327: Operation Barbershop: CC BY-ND, not plain CC BY.
- Charge (2022): no licence statement found on its Blender Studio pages.
- The Kid (1921): most copies are the 1971 reissue, with Chaplin's later
  score and cuts, still in copyright.
- Beverly Hillbillies S01E06: only a 320x240 copy.

## Artwork

Posters, backdrops, logos and people's photos come from TMDb through
Jellyfin. TMDb does not license them; they are uploads by its users.

- Blender films: Blender's own posters and stills, under the films'
  licences. Fine to show.
- Public-domain films: TMDb's first poster is often a modern one (a home
  video cover or a restoration's) with its own copyright. `fixup` picks
  each film's own release poster from TMDb's list instead: the 1926
  United Artists one-sheet for The General, a 1920s reissue poster for
  The Immigrant, Albin Grau's 1922 poster for Nosferatu, the 1968 one-sheet
  for Night of the Living Dead and the 1940 one-sheet for His Girl Friday.
  The first three were published before 1931 and are in the public domain.
  The last two rest on the same grounds as their films (no notice; no
  renewal), which was not checked for the posters themselves. Backdrops
  are stills from the films.
- The logos (title art) TMDb has for the public-domain films are modern
  designs by its users. They are type, but their status is unclear.
- The Beverly Hillbillies: TMDb's backdrops are colour publicity photos
  from later seasons and its logo is modern, so `fixup` removes them and
  uses a still from S01E01 as the backdrop. The series poster is a modern
  DVD cover: unclear, keep it out of close-ups. Episode stills are frames
  from the public-domain episodes.
- People's photos are publicity photos of unknown status.
- Overviews and biographies are TMDb's text (often from Wikipedia).

## Screenshots

`--headless` runs of the Steam build (`build-steam/manatee`) with
`--dev-session ~/manatee-demo/dev-session.json` and a scratch
`--config-dir`, taken with `shot` (the whole view: panorama and screen) at
1920x1080 and 3840x2160 (`--size`). Valve asks for at least five,
1920x1080 or larger, 16:9. Before the run, Continue Watching was filled by
setting resume points on four titles through Jellyfin's API.

| Shot | Panorama | What | Images of unclear status |
|---|---|---|---|
| 01 home | Alps | Spring as the hero, Continue Watching | none (the Beverly Hillbillies card is an episode still) |
| 02 film | Lakeside | Spring's page | Blender staff photos in the cast row |
| 03 show | Meadow | The Beverly Hillbillies, season 1 | none |
| 04 player | Lakeside | Spring at 4:10 with the controls and view menu | none |
| 05 environments | Beach | the picker over home | as 01 |
| 06 person | Night sky | Buster Keaton | his photo (a 1920s portrait, source not checked) |
| 07 settings | Fireplace | Settings, signed in | none |
| 08 welcome | Lakeside | the first-run page | none |

The script for these runs was not kept in the repository; each shot is a
`--script` line of the commands in [testing.md](testing.md), for example
`env lakeside; play-item ID; wait-loaded; seek 249.9; wait 0.1; pause;
wait 2; play; wait 0.3; shot PATH; quit`. The welcome page needs a fresh
config dir and no session; `MANATEE_UXPLAY=tools/fake_airplay.py` stands
in for the bundled UxPlay so the AirPlay card shows, as in the Steam
build.
