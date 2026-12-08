#!/usr/bin/env python3
"""A stand-in for a Seerr 3.5 server, for testing without a real one.

Response shapes follow Seerr's own OpenAPI file (seerr-api.yml) and server
code (server/models, server/entity, server/routes) at v3.5.1. It serves a
small invented catalog with artwork, search, discovery, movie and show
details, requests that move on by themselves (pending, approved,
downloading with progress, available), quota and permission errors, and
sessions that expire. Detail pages get ratings (Rotten Tomatoes and IMDb),
recommendations, budgets, release dates, networks, the next episode's air
date, and people with biographies and their films and shows. The Lantern
Keeper films and four more (tmdb 930001 to 930007) are in the fake
Jellyfin's library.

Sign-in works as in Seerr: Jellyfin Quick Connect, where this server asks
the Jellyfin server (--jellyfin, normally tools/fake_jellyfin.py) for a code
and later checks it and signs in with it. Local sign-in is off.

    python3 tools/fake_seerr.py [--port 5055] [--jellyfin http://127.0.0.1:8097]
        [--approve-after S] [--download-seconds S] [--auto-approve]
        [--movie-quota N] [--no-request] [--expire-after S] [--no-partial]
        [--import-user]

The API key is "fake-seerr-api-key".

Each request made is logged as a SEERR line on stderr.
"""
import argparse
import json
import re
import secrets
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

VERSION = "3.5.1"
# Seerr's numbers (server/constants/media.ts, server/lib/permissions.ts).
UNKNOWN, PENDING, PROCESSING, PARTIAL, AVAILABLE = 1, 2, 3, 4, 5
R_PENDING, R_APPROVED, R_DECLINED, R_FAILED, R_COMPLETED = 1, 2, 3, 4, 5
P_ADMIN, P_REQUEST, P_AUTO_APPROVE = 2, 32, 128
NO_ACCESS = {"status": 403, "error": "You do not have permission to access this endpoint"}
SEERR_AUTH = 'MediaBrowser Client="Seerr", Device="Seerr", DeviceId="Qk9UX3NlZXJy", Version="%s"' % VERSION

# The fake Jellyfin library's ids (tools/fake_jellyfin.py).
JF_MOVIE = "0000000000000000000000000000fa4e"
JF_SHOW = "00000000000000000000000000005e0a"
JF_FILMS = {930000 + n: "000000000000000000000000000c%04d" % n for n in range(1, 8)}

args = None
lock = threading.RLock()
users = {}      # id -> user
sessions = {}   # sid -> (user id, created)
requests = []   # request dicts, oldest first
media = {}      # (type, tmdb id) -> media dict
qc = {}         # secret -> code
images = {}
next_ids = {"user": 1, "request": 1, "media": 1, "season": 1}


def now():
    return time.time()


def iso(t):
    return datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.000Z")


def day(offset):
    return (datetime.now(timezone.utc) + timedelta(days=offset)).strftime("%Y-%m-%d")


def new_id(kind):
    with lock:
        n = next_ids[kind]
        next_ids[kind] += 1
    return n


# ---------------------------------------------------------------- catalog

PEOPLE = ["Pat Example", "Robin Vale", "Sam Okafor", "Lee Marsh", "Ana Ruiz", "Kit Moreau", "Jo Lindqvist",
          "Mika Sato", "Dev Anand", "Noor Haddad", "Ivy Chen", "Tom Brandt"]

MOVIES = [
    # tmdb, title, release offset (days), vote, genres, runtime, cert, overview
    (900001, "Test Clip", -900, 7.5, ["Drama"], 1, "PG", "A generated test clip with an external subtitle."),
    (910001, "The Glass Orchard", -40, 7.9, ["Drama", "Mystery"], 118, "PG-13",
     "A botanist returns to the island where her mother vanished and finds the greenhouse still lit."),
    (910002, "Northbound", -120, 7.1, ["Thriller"], 104, "R",
     "Two strangers share the last night train out of a city that is shutting its borders at dawn."),
    (910003, "Paper Lanterns", -300, 6.8, ["Romance", "Comedy"], 97, "PG",
     "A wedding planner and a fireworks technician keep ruining each other's best day of the year."),
    (910004, "Low Tide", -15, 7.4, ["Adventure"], 126, "PG-13",
     "When the sea pulls back two miles in one night, a fishing town walks out to see what it left."),
    (910005, "Small Hours", -600, 8.1, ["Drama"], 132, "R",
     "A night shift at a city hospital, told from the chairs in the waiting room."),
    (910006, "Copper Sky", -75, 6.5, ["Science Fiction"], 111, "PG-13",
     "The first crew on a mining moon starts hearing weather reports for a planet that is not there."),
    (910007, "The Long Kitchen", -200, 7.0, ["Comedy", "Drama"], 99, "PG-13",
     "Three generations run one restaurant and agree on nothing but the bread."),
    (910008, "Signal Fire", -5, 7.7, ["Action", "Thriller"], 121, "R",
     "A lighthouse keeper intercepts a message meant for a ship that sank forty years ago."),
    (910009, "Winter Garden", 30, 0, ["Drama"], 0, "", "A family spends one last season in the house before it is sold."),
    (910010, "Half Moon Bay", 55, 0, ["Comedy"], 0, "", "A surf school with one student and four instructors."),
    (910011, "Iron Meadow", 80, 0, ["Western"], 0, "", "A rancher hires the only lawyer in three counties."),
    (910012, "The Quiet Room", 120, 0, ["Horror"], 0, "", "A recording studio where every take has one extra voice."),
    # In the fake Jellyfin's library.
    (930001, "The Lantern Keeper", "2019-03-05", 7.6, ["Drama", "Mystery"], 118, "PG-13",
     "On an island cut off by winter storms, a young keeper takes over her grandfather's lighthouse."),
    (930002, "The Lantern Keeper: Embers", "2021-03-05", 7.8, ["Drama", "Adventure", "Mystery"], 132, "PG-13",
     "Two years after the night of the storm bell, Mara Quill has kept the light alone."),
    (930003, "The Lantern Keeper: Dawn", "2024-03-05", 7.4, ["Drama", "Adventure"], 125, "PG-13",
     "The last crossing of the season, and the first dawn without the light."),
    (930004, "Harbor Glass", "2012-03-05", 7.1, ["Drama", "Romance"], 104, "R",
     "A glassblower and a ferry captain share one summer in a harbour town that is about to be flooded."),
    (930005, "Quiet Engines", "2017-03-05", 6.9, ["Science Fiction", "Mystery"], 111, "PG-13",
     "An engineer on a cargo ship hears the engines stop, though the ship keeps moving."),
    (930006, "Saltwater Hymn", "2015-03-05", 7.3, ["Drama", "Music"], 98, "PG",
     "A church choir in a fishing village sings for the boats that are late."),
    (930007, "Field of Kites", "2022-03-05", 7.9, ["Adventure", "Family"], 95, "PG",
     "Two sisters fly kites on the cliffs every day for a year, waiting for their father's ship."),
]

# Rotten Tomatoes critics and audience, IMDb; others are made up from the vote.
RATINGS = {930002: (91, 85, 7.9), 930001: (88, 90, 7.6), 910006: (41, 58, 5.9), 900002: (94, 89, 8.1)}
LANTERN = {930001, 930002, 930003}
LANTERN_CAST = [("Ana Ruiz", "Mara Quill"), ("Robin Vale", "Tobias Wren"), ("Sam Okafor", "Harbourmaster Eze"),
                ("Ivy Chen", "Lin"), ("Tom Brandt", "Captain Haldor"), ("Lee Marsh", "Old Quill")]
NETWORKS = ["Fake Network", "Channel Nine", "Northline", "Harbour TV"]

# People: born, place, died, biography (others get a short one).
BIOS = {
    "Ana Ruiz": ("1974-05-12", "Valencia, Spain", None,
                 "Ana Ruiz grew up above her family's bakery in Valencia and began acting in street theatre at "
                 "sixteen. A decade on the Madrid stage led to her first film, Harbor Glass, which won her the "
                 "Goya for best new actress. She has since worked in four languages, and is known for long takes, "
                 "few words and parts written for her by Kit Moreau, with whom she has made five films."),
    "Lee Marsh": ("1950-07-30", "Halifax, Nova Scotia, Canada", "2023-01-14",
                  "Lee Marsh worked as a fisherman and ferry mate before a director heard him tell a story in a bar "
                  "and cast him on the spot. Over forty years he played sailors, judges and grandfathers in more "
                  "than sixty films."),
    "Kit Moreau": ("1979-12-01", "Lyon, France", None,
                   "Kit Moreau shot music videos in Lyon before writing and directing her first feature, Harbor "
                   "Glass. Her films are set by the sea and lit by practical light only."),
}

SHOWS = [
    # tmdb, tvdb, name, first air offset, vote, genres, seasons (episode counts), status, overview
    (900002, 800002, "Test Show", -1200, 7.2, ["Comedy"], [2, 2, 8], "Returning Series", "A show made of the test clip."),
    (920001, 820001, "Harbor Lights", -800, 8.0, ["Drama", "Crime"], [8, 8, 10], "Returning Series",
     "A port city's night shift of detectives, dockworkers and the people they keep running into."),
    (920002, 820002, "The Archivists", -400, 7.6, ["Mystery"], [6, 6], "Returning Series",
     "Librarians who restore damaged books start finding notes written to them."),
    (920003, 820003, "Ridge Line", -1500, 7.3, ["Adventure", "Drama"], [10, 10, 10, 8], "Ended",
     "Mountain rescue volunteers and the town that depends on them."),
    (920004, 820004, "Static", -90, 6.9, ["Science Fiction"], [8], "Returning Series",
     "A late-night radio host takes calls from listeners who say it is next year."),
    (920005, 820005, "Second Breakfast", -30, 7.8, ["Comedy"], [10], "Returning Series",
     "A cafe that only opens between nine and eleven, and the regulars who plan their lives around it."),
    (920006, 820006, "Open Water", 40, 0, ["Documentary"], [6], "In Production",
     "Long distance swimmers attempt the crossings no one has finished."),
]

# Titles Seerr turns down or fails when asked for.
DECLINE = {910006}
FAIL = {920004}


def poster(kind, tmdb):
    return "/%s%d.png" % (kind, tmdb)


def cast_for(tmdb):
    if tmdb in LANTERN:
        return [{"id": 700000 + PEOPLE.index(n), "castId": k, "character": r, "creditId": "c%d%d" % (tmdb, k),
                 "gender": 0, "name": n, "order": k, "profilePath": "/c%d.png" % (700000 + PEOPLE.index(n))}
                for k, (n, r) in enumerate(LANTERN_CAST)]
    out = []
    for k in range(4):
        n = (tmdb + k * 5) % len(PEOPLE)
        pid = 700000 + n
        out.append({"id": pid, "castId": k, "character": ["Ines", "Marlow", "The Captain", "Dr. Holt", "June",
                                                           "Felix"][(tmdb + k) % 6],
                    "creditId": "c%d%d" % (tmdb, k), "gender": 0, "name": PEOPLE[n], "order": k,
                    "profilePath": "/c%d.png" % pid})
    return out


def movie_row(m):
    tmdb, title, off, vote, genres, runtime, cert, overview = m
    return {"tmdb": tmdb, "title": title, "date": off if isinstance(off, str) else day(off), "vote": vote, "genres": genres, "runtime": runtime,
            "cert": cert, "overview": overview}


CAT_MOVIES = {m[0]: movie_row(m) for m in MOVIES}
CAT_SHOWS = {s[0]: {"tmdb": s[0], "tvdb": s[1], "name": s[2], "date": day(s[3]), "vote": s[4], "genres": s[5],
                    "seasons": s[6], "status": s[7], "overview": s[8]} for s in SHOWS}


def genre_list(names):
    return [{"id": 10000 + sum(map(ord, g)) % 1000, "name": g} for g in names]


def get_media(mtype, tmdb, create=False):
    key = (mtype, tmdb)
    with lock:
        if key not in media and create:
            mid = next_ids["media"]
            next_ids["media"] += 1
            show = CAT_SHOWS.get(tmdb) if mtype == "tv" else None
            media[key] = {"id": mid, "mediaType": mtype, "tmdbId": tmdb, "tvdbId": show["tvdb"] if show else None,
                          "imdbId": None, "status": UNKNOWN, "status4k": UNKNOWN, "createdAt": iso(now()),
                          "updatedAt": iso(now()), "lastSeasonChange": iso(now()), "mediaAddedAt": None,
                          "serviceId": None, "serviceId4k": None, "externalServiceId": None,
                          "externalServiceId4k": None, "externalServiceSlug": None, "externalServiceSlug4k": None,
                          "ratingKey": None, "ratingKey4k": None, "jellyfinMediaId": None,
                          "jellyfinMediaId4k": None, "seasons": [], "downloadStatus": [], "downloadStatus4k": []}
        return media.get(key)


def season_entry(n, status):
    return {"id": new_id("season"), "seasonNumber": n, "status": status, "status4k": UNKNOWN,
            "createdAt": iso(now()), "updatedAt": iso(now())}


def seed():
    """The owner account, library titles and a title someone else asked for."""
    make_user({"Id": "a11ce0000000000000000000000000ad", "Name": "admin"}, admin=True)
    if args.import_user:
        make_user({"Id": "f00dfeedf00dfeedf00dfeedf00dfeed", "Name": "tester"})
    m = get_media("movie", 900001, True)
    m.update(status=AVAILABLE, jellyfinMediaId=JF_MOVIE, mediaAddedAt=iso(now() - 86400 * 30))
    t = get_media("tv", 900002, True)
    t.update(status=PARTIAL, jellyfinMediaId=JF_SHOW)
    t["seasons"] = [season_entry(1, AVAILABLE), season_entry(2, AVAILABLE)]
    for tmdb, jf_id in JF_FILMS.items():
        get_media("movie", tmdb, True).update(status=AVAILABLE, jellyfinMediaId=jf_id,
                                              mediaAddedAt=iso(now() - 86400 * 60))
    # Someone else's: in Seerr, not in the library yet.
    m = get_media("movie", 910005, True)
    m.update(status=AVAILABLE)


def media_info(mtype, tmdb, with_requests=False):
    """The mediaInfo object Seerr puts on results (no requests) and on
    detail pages (with requests)."""
    advance()
    m = get_media(mtype, tmdb)
    if not m:
        return None
    out = dict(m)
    out["seasons"] = [dict(s) for s in m["seasons"]]
    if with_requests:
        out["requests"] = [request_json(r, nested=True) for r in requests if r["mediaKey"] == (mtype, tmdb)]
        out["issues"] = []
    else:
        out["watchlists"] = []
    return out


def movie_result(c):
    return {"id": c["tmdb"], "mediaType": "movie", "popularity": 50 + c["vote"], "posterPath": poster("p", c["tmdb"]),
            "backdropPath": poster("b", c["tmdb"]), "voteCount": 400, "voteAverage": c["vote"],
            "genreIds": [g["id"] for g in genre_list(c["genres"])], "overview": c["overview"], "originalLanguage": "en",
            "title": c["title"], "originalTitle": c["title"], "releaseDate": c["date"], "adult": False, "video": False,
            "mediaInfo": media_info("movie", c["tmdb"])}


def tv_result(c):
    return {"id": c["tmdb"], "mediaType": "tv", "popularity": 50 + c["vote"], "posterPath": poster("p", c["tmdb"]),
            "backdropPath": poster("b", c["tmdb"]), "voteCount": 300, "voteAverage": c["vote"],
            "genreIds": [g["id"] for g in genre_list(c["genres"])], "overview": c["overview"], "originalLanguage": "en",
            "name": c["name"], "originalName": c["name"], "originCountry": ["US"], "firstAirDate": c["date"],
            "mediaInfo": media_info("tv", c["tmdb"])}


def person_result(name):
    n = PEOPLE.index(name)
    return {"id": 700000 + n, "name": name, "popularity": 10, "profilePath": "/c%d.png" % (700000 + n),
            "adult": False, "mediaType": "person", "knownFor": []}


def person_ref(name, **extra):
    pid = 700000 + PEOPLE.index(name)
    return {"id": pid, "name": name, "profilePath": "/c%d.png" % pid, "gender": 0, **extra}


def crew_for(tmdb):
    """A director, a writer and a producer, the same ones each time."""
    if tmdb in LANTERN:
        names = ("Kit Moreau", "Jo Lindqvist", "Noor Haddad")
    else:
        names = tuple(PEOPLE[(tmdb + k * 3) % len(PEOPLE)] for k in (1, 2, 3))
    return [person_ref(names[0], job="Director", department="Directing", creditId="d%d" % tmdb),
            person_ref(names[1], job="Screenplay", department="Writing", creditId="w%d" % tmdb),
            person_ref(names[2], job="Producer", department="Production", creditId="r%d" % tmdb)]


def shift(date, days):
    return (datetime.strptime(date, "%Y-%m-%d") + timedelta(days=days)).strftime("%Y-%m-%d")


def movie_details(c):
    released = c["date"] <= day(0)
    budget = (c["tmdb"] % 9 + 3) * 10000000 if released else 0
    dates = [{"certification": c["cert"], "iso_639_1": "", "note": "", "release_date": c["date"] + "T00:00:00.000Z",
              "type": 3}]
    if released:
        dates += [{"certification": "", "iso_639_1": "", "note": "", "release_date": shift(c["date"], d) +
                   "T00:00:00.000Z", "type": t} for d, t in ((66, 4), (101, 5))]
    out = {"id": c["tmdb"], "imdbId": "tt%07d" % c["tmdb"], "adult": False, "backdropPath": poster("b", c["tmdb"]),
           "posterPath": poster("p", c["tmdb"]), "budget": budget, "genres": genre_list(c["genres"]), "homepage": "",
           "originalLanguage": "en", "originalTitle": c["title"], "overview": c["overview"], "popularity": 50,
           "relatedVideos": [], "productionCountries": [],
           "productionCompanies": [{"id": 1, "name": "North Pier Pictures", "originCountry": "GB"}] +
           ([{"id": 2, "name": "Lamp House", "originCountry": "US"}] if c["tmdb"] in LANTERN else []),
           "releaseDate": c["date"],
           "releases": {"results": [{"iso_3166_1": "US", "rating": "", "release_dates": dates}]},
           "revenue": int(budget * (2.6 + c["tmdb"] % 5 * 1.3)), "runtime": c["runtime"] or None,
           "spokenLanguages": [{"iso_639_1": "en", "name": "English"}],
           "status": "Released" if released else "Post Production", "tagline": "", "title": c["title"],
           "video": False, "voteAverage": c["vote"], "voteCount": 400,
           "credits": {"cast": cast_for(c["tmdb"]), "crew": crew_for(c["tmdb"])},
           "externalIds": {"imdbId": "tt%07d" % c["tmdb"]},
           "keywords": [], "watchProviders": [], "onUserWatchlist": False,
           "mediaInfo": media_info("movie", c["tmdb"], True)}
    if c["tmdb"] in LANTERN:
        out["collection"] = {"id": 990001, "name": "The Lantern Keeper Collection", "posterPath": "/p990001.png",
                             "backdropPath": "/b990001.png"}
    return out


def ratings_for(tmdb, vote):
    if tmdb in RATINGS:
        return RATINGS[tmdb]
    critics = max(10, min(99, int(vote * 12 - 8 + tmdb % 7)))
    return critics, max(20, min(98, critics - 6 + tmdb % 11)), round(vote - 0.3, 1)


def rt_json(title, year, critics, audience):
    return {"title": title, "year": year, "url": "https://www.rottentomatoes.com/m/fake",
            "criticsRating": "Certified Fresh" if critics >= 90 else "Fresh" if critics >= 60 else "Rotten",
            "criticsScore": critics, "audienceRating": "Upright" if audience >= 60 else "Spilled",
            "audienceScore": audience}


def recommendations(kind, tmdb):
    pool = CAT_MOVIES if kind == "movie" else CAT_SHOWS
    other = [c for t, c in pool.items() if t != tmdb and c["date"] <= day(0)]
    other.sort(key=lambda c: (c["tmdb"] * 2654435761 + tmdb) & 0xffff)
    return [movie_result(c) if kind == "movie" else tv_result(c) for c in other[:10]]


def person_details(pid):
    name = PEOPLE[pid - 700000]
    born, place, died, bio = BIOS.get(name, ("19%02d-0%d-1%d" % (60 + pid % 35, pid % 9 + 1, pid % 9), "London, England",
                                             None, "%s is an actor and writer." % name))
    return {"id": pid, "name": name, "birthday": born, "deathday": died, "knownForDepartment":
            "Directing" if name == "Kit Moreau" else "Writing" if name == "Jo Lindqvist" else "Acting",
            "alsoKnownAs": [], "gender": 0, "biography": bio, "popularity": 10, "placeOfBirth": place,
            "profilePath": "/c%d.png" % pid, "adult": False, "imdbId": "nm%07d" % pid, "homepage": None}


def combined_credits(pid):
    cast, crew = [], []
    for c in CAT_MOVIES.values():
        for p in cast_for(c["tmdb"]):
            if p["id"] == pid:
                cast.append({**movie_result(c), "character": p["character"], "creditId": p["creditId"]})
        for p in crew_for(c["tmdb"]):
            if p["id"] == pid:
                crew.append({**movie_result(c), "job": p["job"], "department": p["department"],
                             "creditId": p["creditId"]})
    for c in CAT_SHOWS.values():
        for p in cast_for(c["tmdb"]):
            if p["id"] == pid:
                cast.append({**tv_result(c), "character": p["character"], "creditId": p["creditId"],
                             "episodeCount": sum(c["seasons"])})
    return {"id": pid, "cast": cast, "crew": crew}


def tv_details(c):
    seasons = [{"airDate": c["date"], "id": c["tmdb"] * 10 + n, "episodeCount": count, "name": "Season %d" % n,
                "overview": "", "posterPath": poster("p", c["tmdb"]), "seasonNumber": n}
               for n, count in enumerate(c["seasons"], 1)]
    seasons.insert(0, {"airDate": c["date"], "id": c["tmdb"] * 10, "episodeCount": 1, "name": "Specials",
                       "overview": "", "posterPath": None, "seasonNumber": 0})
    return {"id": c["tmdb"], "backdropPath": poster("b", c["tmdb"]), "posterPath": poster("p", c["tmdb"]),
            "contentRatings": {"results": [{"iso_3166_1": "US", "rating": "TV-14"}]},
            "episodeRunTime": [45], "firstAirDate": c["date"], "genres": genre_list(c["genres"]), "homepage": "",
            "createdBy": [person_ref(PEOPLE[(c["tmdb"] + 6) % len(PEOPLE)])],
            "inProduction": c["status"] != "Ended", "relatedVideos": [], "languages": ["en"],
            "lastAirDate": c["date"], "name": c["name"],
            "networks": [{"id": 1, "name": NETWORKS[c["tmdb"] % len(NETWORKS)] if c["tmdb"] != 900002
                          else "Fake Network", "originCountry": "US"}],
            "nextEpisodeToAir": {"id": c["tmdb"] * 7, "airDate": day(9), "episodeNumber": c["seasons"][-1] + 1,
                                 "seasonNumber": len(c["seasons"]), "name": "Next Week", "overview": "",
                                 "voteAverage": 0, "stillPath": None} if c["status"] == "Returning Series" else None,
            "numberOfEpisodes": sum(c["seasons"]),
            "numberOfSeasons": len(c["seasons"]), "originCountry": ["US"], "originalLanguage": "en",
            "originalName": c["name"], "overview": c["overview"], "popularity": 40, "productionCompanies": [],
            "productionCountries": [], "spokenLanguages": [], "seasons": seasons, "status": c["status"],
            "tagline": "", "type": "Scripted", "voteAverage": c["vote"], "voteCount": 300,
            "credits": {"cast": cast_for(c["tmdb"]), "crew": []},
            "externalIds": {"tvdbId": c["tvdb"], "imdbId": "tt%07d" % c["tmdb"]}, "keywords": [],
            "watchProviders": [], "onUserWatchlist": False, "mediaInfo": media_info("tv", c["tmdb"], True)}


def season_details(c, n):
    count = c["seasons"][n - 1]
    eps = [{"id": c["tmdb"] * 1000 + n * 50 + e, "airDate": c["date"], "episodeNumber": e,
            "name": "Chapter %d" % e, "overview": "Episode %d of season %d of %s." % (e, n, c["name"]),
            "productionCode": "", "seasonNumber": n, "showId": c["tmdb"], "voteAverage": 7, "voteCount": 10,
            "stillPath": "/s%d.png" % (c["tmdb"] * 1000 + n * 50 + e)} for e in range(1, count + 1)]
    return {"airDate": c["date"], "id": c["tmdb"] * 10 + n, "name": "Season %d" % n, "overview": "",
            "posterPath": poster("p", c["tmdb"]), "seasonNumber": n, "episodes": eps,
            "externalIds": {"tvdbId": c["tvdb"]}}


# ---------------------------------------------------------------- requests over time

def advance():
    """Moves requests on: pending, approved, downloading, available."""
    t = now()
    with lock:
        for r in requests:
            m = media[r["mediaKey"]]
            age = t - r["created"]
            if r["status"] == R_PENDING and age >= args.approve_after:
                if r["mediaKey"][1] in DECLINE:
                    r["status"] = R_DECLINED
                    m["status"] = UNKNOWN
                    for s in m["seasons"]:
                        if s["seasonNumber"] in r["seasonNumbers"]:
                            s["status"] = UNKNOWN
                    r["updated"] = t
                    continue
                r["status"] = R_APPROVED
                r["approvedAt"] = t
                r["updated"] = t
            if r["status"] == R_APPROVED:
                since = t - r.get("approvedAt", t)
                if r["mediaKey"][1] in FAIL:
                    r["status"] = R_FAILED
                    m["status"] = PROCESSING
                    m["downloadStatus"] = []
                    continue
                total = 4.2e9
                if since < args.download_seconds:
                    m["status"] = PROCESSING if m["status"] != PARTIAL else PARTIAL
                    left = total * (1 - since / args.download_seconds)
                    m["serviceId"], m["externalServiceId"] = 0, r["id"]
                    m["downloadStatus"] = [{"mediaType": r["type"], "externalId": r["id"], "size": total,
                                            "sizeLeft": left, "status": "downloading", "timeLeft": "00:05:00",
                                            "estimatedCompletionTime": iso(t + 300), "title": "release",
                                            "downloadId": "d%d" % r["id"]}]
                    for s in m["seasons"]:
                        if s["seasonNumber"] in r["seasonNumbers"] and s["status"] != AVAILABLE:
                            s["status"] = PROCESSING
                else:
                    r["status"] = R_COMPLETED
                    m["downloadStatus"] = []
                    if r["type"] == "tv":
                        for s in m["seasons"]:
                            if s["seasonNumber"] in r["seasonNumbers"]:
                                s["status"] = AVAILABLE
                        total_seasons = len(CAT_SHOWS[r["mediaKey"][1]]["seasons"])
                        done = sum(1 for s in m["seasons"] if s["status"] == AVAILABLE)
                        m["status"] = AVAILABLE if done >= total_seasons else PARTIAL
                    else:
                        m["status"] = AVAILABLE
                    if not m["jellyfinMediaId"]:
                        m["jellyfinMediaId"] = JF_SHOW if r["type"] == "tv" else JF_MOVIE
                    m["mediaAddedAt"] = iso(t)
                    r["updated"] = t
                    sys.stderr.write("SEERR available %s %d\n" % (r["type"], r["mediaKey"][1]))


def request_json(r, nested=False):
    out = {"id": r["id"], "status": r["status"], "createdAt": iso(r["created"]), "updatedAt": iso(r["updated"]),
           "type": r["type"], "is4k": False, "serverId": 0, "profileId": 1, "rootFolder": "/media",
           "languageProfileId": None, "tags": [], "isAutoRequest": False, "ignoreQuota": False,
           "seasonCount": len(r["seasonNumbers"]),
           "seasons": [{"id": r["id"] * 100 + n, "seasonNumber": n,
                        "status": R_APPROVED if r["status"] == R_COMPLETED else r["status"],
                        "createdAt": iso(r["created"]), "updatedAt": iso(r["updated"])} for n in r["seasonNumbers"]],
           "requestedBy": user_json(users[r["user"]]), "modifiedBy": None}
    if not nested:
        m = media[r["mediaKey"]]
        out["media"] = dict(m)
        out["profileName"] = "Any"
    return out


# ---------------------------------------------------------------- users and sessions

def user_json(u):
    return {k: u[k] for k in ("id", "email", "jellyfinUsername", "username", "jellyfinUserId", "userType",
                              "permissions", "avatar", "createdAt", "updatedAt", "requestCount", "displayName",
                              "movieQuotaLimit", "movieQuotaDays", "tvQuotaLimit", "tvQuotaDays", "warnings")}


def make_user(jf_user, admin=False):
    uid = new_id("user")
    perms = P_ADMIN if admin else 0 if args.no_request else P_REQUEST
    if args.auto_approve:
        perms |= P_AUTO_APPROVE
    u = {"id": uid, "email": jf_user["Name"], "jellyfinUsername": jf_user["Name"], "username": None,
         "jellyfinUserId": jf_user["Id"], "userType": 3, "permissions": perms, "avatar": "/avatarproxy/%s" % jf_user["Id"],
         "createdAt": iso(now()), "updatedAt": iso(now()), "requestCount": 0, "displayName": jf_user["Name"],
         "movieQuotaLimit": args.movie_quota or None, "movieQuotaDays": 7 if args.movie_quota else None,
         "tvQuotaLimit": None, "tvQuotaDays": None, "warnings": []}
    users[uid] = u
    return u


def quota(u):
    week = now() - 7 * 86400
    used = sum(1 for r in requests if r["user"] == u["id"] and r["type"] == "movie" and r["created"] >= week)
    limit = u["movieQuotaLimit"] or 0
    movie = {"days": u["movieQuotaDays"] or 0, "limit": limit, "used": used,
             "remaining": max(0, limit - used) if limit else None, "restricted": bool(limit) and used >= limit}
    tv_used = sum(len(r["seasonNumbers"]) for r in requests if r["user"] == u["id"] and r["type"] == "tv")
    tv = {"days": 0, "limit": 0, "used": tv_used, "remaining": None, "restricted": False}
    if movie["remaining"] is None:
        del movie["remaining"]
    del tv["remaining"]
    return {"movie": movie, "tv": tv}


def jellyfin(method, path, body=None):
    req = urllib.request.Request(args.jellyfin + path, method=method,
                                 data=json.dumps(body).encode() if body is not None else (b"" if method == "POST" else None),
                                 headers={"Authorization": SEERR_AUTH, "Content-Type": "application/json",
                                          "Accept": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=8) as res:
            return res.status, json.loads(res.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, None
    except OSError:
        return 0, None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def reply(self, code, obj=None, ctype="application/json", raw=None, cookie=None):
        body = raw if raw is not None else (json.dumps(obj).encode() if obj is not None else b"")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.end_headers()
        self.wfile.write(body)

    def error(self, code, message):
        return self.reply(code, {"message": message})

    def query(self):
        return {k: v[0] for k, v in urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query).items()}

    def user(self):
        """The signed-in user from the cookie or an API key (as Seerr's checkUser)."""
        if self.headers.get("X-Api-Key"):
            if self.headers.get("X-Api-Key") != "fake-seerr-api-key":
                return None
            # The key acts as the owner (user 1), or as X-API-User.
            return users.get(int(self.headers.get("X-API-User") or 1))
        m = re.search(r"connect\.sid=([^;]+)", self.headers.get("Cookie", ""))
        if not m or m.group(1) not in sessions:
            return None
        uid, created = sessions[m.group(1)]
        if args.expire_after and now() - created > args.expire_after:
            sys.stderr.write("SEERR session expired\n")
            del sessions[m.group(1)]
            return None
        return users.get(uid)

    def body(self):
        n = int(self.headers.get("Content-Length", "0") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            return json.loads(raw) if raw else {}
        except ValueError:
            return {}

    # ---- GET

    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        q = self.query()
        if path.startswith("/imageproxy/tmdb/t/p/"):
            return self.image(path)
        if path == "/api/v1/status":
            return self.reply(200, {"version": VERSION, "commitTag": "fake", "updateAvailable": False,
                                    "commitsBehind": 0, "restartRequired": False})
        if path == "/api/v1/settings/public":
            return self.reply(200, {"initialized": True, "applicationTitle": "Seerr", "applicationUrl": "",
                                    "hideAvailable": False, "hideBlocklisted": False, "hideRequested": False,
                                    "localLogin": False, "mediaServerLogin": True, "movie4kEnabled": False,
                                    "series4kEnabled": False, "discoverRegion": "", "streamingRegion": "",
                                    "originalLanguage": "", "mediaServerType": 2,
                                    "partialRequestsEnabled": not args.no_partial, "enableSpecialEpisodes": False,
                                    "cacheImages": True, "vapidPublic": args.vapid, "enablePushRegistration": False,
                                    "locale": "en", "emailEnabled": False, "userEmailRequired": False,
                                    "newPlexLogin": True, "youtubeUrl": "", "jellyfinExternalHost": args.jellyfin,
                                    "jellyfinForgotPasswordUrl": "", "plexClientIdentifier": "", "versionCheck": True})
        if path == "/api/v1/auth/jellyfin/quickconnect/check":
            secret = q.get("secret", "")
            if not re.fullmatch(r"[A-Fa-f0-9]{8,128}", secret):
                return self.error(400, "Invalid secret format")
            status, res = jellyfin("GET", "/QuickConnect/Connect?secret=" + secret)
            if status != 200:
                return self.error(status or 500, "Failed to check Quick Connect status")
            return self.reply(200, {"authenticated": bool(res.get("Authenticated"))})
        u = self.user()
        if not u:
            return self.reply(403, NO_ACCESS)
        if path == "/api/v1/auth/me":
            return self.reply(200, user_json(u))
        m = re.fullmatch(r"/api/v1/user/(\d+)/quota", path)
        if m:
            target = users.get(int(m.group(1)))
            if not target:
                return self.error(404, "User not found.")
            return self.reply(200, quota(target))
        m = re.fullmatch(r"/api/v1/user/(\d+)", path)
        if m and int(m.group(1)) in users:
            return self.reply(200, user_json(users[int(m.group(1))]))
        if path == "/api/v1/user":
            take, skip = int(q.get("take", 10)), int(q.get("skip", 0))
            lst = list(users.values())
            return self.reply(200, {"pageInfo": {"pages": 1, "pageSize": take, "results": len(lst), "page": 1},
                                    "results": [user_json(x) for x in lst[skip:skip + take]]})
        if path == "/api/v1/search":
            return self.search(q.get("query", ""), int(q.get("page", 1)))
        if path.startswith("/api/v1/discover/"):
            return self.discover(path[len("/api/v1/discover/"):])
        m = re.fullmatch(r"/api/v1/movie/(\d+)", path)
        if m:
            c = CAT_MOVIES.get(int(m.group(1)))
            return self.reply(200, movie_details(c)) if c else self.error(404, "Unable to retrieve movie.")
        m = re.fullmatch(r"/api/v1/tv/(\d+)", path)
        if m:
            c = CAT_SHOWS.get(int(m.group(1)))
            return self.reply(200, tv_details(c)) if c else self.error(404, "Unable to retrieve series.")
        m = re.fullmatch(r"/api/v1/movie/(\d+)/ratingscombined", path)
        if m:
            c = CAT_MOVIES.get(int(m.group(1)))
            if not c or c["date"] > day(0):
                return self.error(404, "Unable to retrieve movie ratings.")
            critics, audience, imdb = ratings_for(c["tmdb"], c["vote"])
            return self.reply(200, {"rt": rt_json(c["title"], int(c["date"][:4]), critics, audience),
                                    "imdb": {"title": c["title"], "url": "https://www.imdb.com/title/tt%07d" % c["tmdb"],
                                             "criticsScore": imdb, "criticsScoreCount": 5000}})
        m = re.fullmatch(r"/api/v1/tv/(\d+)/ratings", path)
        if m:
            c = CAT_SHOWS.get(int(m.group(1)))
            if not c or c["date"] > day(0):
                return self.error(404, "Unable to retrieve series ratings.")
            critics, audience, _ = ratings_for(c["tmdb"], c["vote"])
            return self.reply(200, rt_json(c["name"], int(c["date"][:4]), critics, audience))
        m = re.fullmatch(r"/api/v1/(movie|tv)/(\d+)/recommendations", path)
        if m:
            res = recommendations(m.group(1), int(m.group(2)))
            return self.reply(200, {"page": 1, "totalPages": 1, "totalResults": len(res), "results": res})
        m = re.fullmatch(r"/api/v1/person/(\d+)(/combined_credits)?", path)
        if m:
            pid = int(m.group(1))
            if not 0 <= pid - 700000 < len(PEOPLE):
                return self.error(404, "Unable to retrieve person.")
            return self.reply(200, combined_credits(pid) if m.group(2) else person_details(pid))
        m = re.fullmatch(r"/api/v1/tv/(\d+)/season/(\d+)", path)
        if m:
            c = CAT_SHOWS.get(int(m.group(1)))
            n = int(m.group(2))
            if not c or n < 1 or n > len(c["seasons"]):
                return self.error(404, "Unable to retrieve season.")
            return self.reply(200, season_details(c, n))
        if path == "/api/v1/request":
            return self.request_list(u, q)
        return self.error(404, "Not found")

    def image(self, path):
        name = path.rsplit("/", 1)[-1]
        size = path.split("/")[-2]
        m = re.fullmatch(r"([pbcs])(\d+)\.png", name)
        if not m:
            return self.reply(404)
        kind, n = m.group(1), int(m.group(2))
        w = 780 if size == "original" else int(size[1:])
        h = {"p": w * 3 // 2, "b": w * 9 // 16, "c": w * 3 // 2, "s": w * 9 // 16}[kind]
        key = (name, w)
        if key not in images:
            seed = n * 2654435761 & 0xffffffff
            top = (seed % 180 + 40, (seed >> 8) % 160 + 50, (seed >> 16) % 180 + 40)
            bottom = (top[0] // 5, top[1] // 5, top[2] // 4)
            images[key] = png(w, h, top, bottom)
        return self.reply(200, raw=images[key], ctype="image/png")

    def search(self, text, page):
        text = text.lower().strip()
        out = []
        for c in CAT_MOVIES.values():
            if text and text in c["title"].lower():
                out.append(movie_result(c))
        for c in CAT_SHOWS.values():
            if text and text in c["name"].lower():
                out.append(tv_result(c))
        for name in PEOPLE:
            if text and text in name.lower():
                out.append(person_result(name))
        out.sort(key=lambda r: -r.get("popularity", 0))
        return self.reply(200, {"page": page, "totalPages": 1, "totalResults": len(out), "results": out})

    def discover(self, what):
        what = what.split("?")[0]
        today = day(0)
        if what == "trending":
            ids = [("movie", 910004), ("tv", 920005), ("movie", 910008), ("tv", 920001), ("movie", 910001),
                   ("tv", 920004), ("movie", 910002), ("movie", 900001), ("tv", 920002), ("movie", 910006)]
            res = [movie_result(CAT_MOVIES[i]) if t == "movie" else tv_result(CAT_SHOWS[i]) for t, i in ids]
        elif what == "movies":
            res = [movie_result(c) for c in CAT_MOVIES.values() if c["date"] <= today]
            res.sort(key=lambda r: -r["voteAverage"])
        elif what == "tv":
            res = [tv_result(c) for c in CAT_SHOWS.values() if c["date"] <= today]
            res.sort(key=lambda r: -r["voteAverage"])
        elif what == "movies/upcoming":
            res = [movie_result(c) for c in CAT_MOVIES.values() if c["date"] > today]
        elif what == "tv/upcoming":
            res = [tv_result(c) for c in CAT_SHOWS.values() if c["date"] > today]
        else:
            return self.error(404, "Not found")
        return self.reply(200, {"page": 1, "totalPages": 1, "totalResults": len(res), "results": res})

    def request_list(self, u, q):
        advance()
        take, skip = int(q.get("take", 10)), int(q.get("skip", 0))
        mine = [r for r in requests if r["user"] == u["id"] or (u["permissions"] & P_ADMIN and not q.get("requestedBy"))]
        if q.get("requestedBy"):
            mine = [r for r in mine if r["user"] == int(q["requestedBy"])]
        mine = sorted(mine, key=lambda r: -r["id"])
        page = mine[skip:skip + take]
        return self.reply(200, {"pageInfo": {"pages": max(1, -(-len(mine) // take)), "pageSize": take,
                                             "results": len(mine), "page": skip // take + 1},
                                "results": [request_json(r) for r in page],
                                "serviceErrors": {"radarr": [], "sonarr": []}})

    # ---- POST

    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        data = self.body()
        if path == "/api/v1/auth/jellyfin/quickconnect/initiate":
            status, res = jellyfin("POST", "/QuickConnect/Initiate")
            if status != 200 or not res:
                return self.error(500, "Failed to initiate quick connect.")
            qc[res["Secret"]] = res["Code"]
            sys.stderr.write("SEERR quick connect code issued\n")
            return self.reply(200, {"code": res["Code"], "secret": res["Secret"]})
        if path == "/api/v1/auth/jellyfin/quickconnect/authenticate":
            secret = data.get("secret", "") if isinstance(data, dict) else ""
            if not re.fullmatch(r"[A-Fa-f0-9]{8,128}", secret):
                return self.error(400, "Secret required")
            status, res = jellyfin("POST", "/Users/AuthenticateWithQuickConnect", {"Secret": secret})
            if status != 200 or not res:
                return self.error(status or 500, "INVALID_CREDENTIALS")
            jf_user = res["User"]
            with lock:
                u = next((x for x in users.values() if x["jellyfinUserId"] == jf_user["Id"]), None)
                if not u:
                    u = make_user(jf_user)
            sid = "s%3A" + secrets.token_urlsafe(24) + "." + secrets.token_urlsafe(16)
            sessions[sid] = (u["id"], now())
            expires = datetime.now(timezone.utc) + timedelta(days=30)
            cookie = "connect.sid=%s; Path=/; Expires=%s; HttpOnly; SameSite=Lax" % (
                sid, expires.strftime("%a, %d %b %Y %H:%M:%S GMT"))
            sys.stderr.write("SEERR signed in user %d\n" % u["id"])
            return self.reply(200, user_json(u), cookie=cookie)
        if path == "/api/v1/auth/logout":
            m = re.search(r"connect\.sid=([^;]+)", self.headers.get("Cookie", ""))
            if m:
                sessions.pop(m.group(1), None)
            return self.reply(200, {"status": "ok"})
        u = self.user()
        if not u:
            return self.reply(403, NO_ACCESS)
        if path == "/api/v1/request":
            return self.create_request(u, data)
        return self.error(404, "Not found")

    def create_request(self, u, body):
        mtype = body.get("mediaType")
        tmdb = body.get("mediaId")
        perms = u["permissions"]
        can = perms & (P_ADMIN | P_REQUEST)
        if mtype == "movie" and not can:
            return self.error(403, "You do not have permission to make movie requests.")
        if mtype == "tv" and not can:
            return self.error(403, "You do not have permission to make series requests.")
        if mtype == "movie" and quota(u)["movie"]["restricted"]:
            return self.error(403, "Movie Quota exceeded.")
        cat = CAT_MOVIES.get(tmdb) if mtype == "movie" else CAT_SHOWS.get(tmdb)
        if not cat:
            return self.error(500, "Unable to retrieve media.")
        advance()
        m = get_media(mtype, tmdb, True)
        seasons = []
        if mtype == "movie":
            active = [r for r in requests if r["mediaKey"] == ("movie", tmdb) and r["status"] in (R_PENDING, R_APPROVED)]
            if active or m["status"] in (AVAILABLE, PROCESSING, PENDING):
                return self.error(409, "Request for this media already exists.")
        else:
            wanted = body.get("seasons")
            total = list(range(1, len(cat["seasons"]) + 1))
            if wanted == "all" or not args.no_partial and wanted is None:
                wanted = total
            if args.no_partial:
                wanted = total
            taken = {s["seasonNumber"] for s in m["seasons"] if s["status"] != UNKNOWN}
            for r in requests:
                if r["mediaKey"] == ("tv", tmdb) and r["status"] in (R_PENDING, R_APPROVED):
                    taken |= set(r["seasonNumbers"])
            seasons = [n for n in wanted if n in total and n not in taken]
            if not seasons:
                return self.error(202, "No seasons available to request")
        auto = perms & (P_ADMIN | P_AUTO_APPROVE)
        r = {"id": new_id("request"), "status": R_APPROVED if auto else R_PENDING, "created": now(),
             "updated": now(), "type": mtype, "mediaKey": (mtype, tmdb), "user": u["id"], "seasonNumbers": seasons}
        if auto:
            r["approvedAt"] = now()
        with lock:
            requests.append(r)
            u["requestCount"] += 1
            if mtype == "movie":
                m["status"] = PROCESSING if auto else PENDING
            else:
                for n in seasons:
                    existing = next((s for s in m["seasons"] if s["seasonNumber"] == n), None)
                    if existing:
                        existing["status"] = PROCESSING if auto else PENDING
                    else:
                        m["seasons"].append(season_entry(n, PROCESSING if auto else PENDING))
                if m["status"] not in (PARTIAL, AVAILABLE):
                    m["status"] = PROCESSING if auto else PENDING
        sys.stderr.write("SEERR request %s %d seasons=%s by user %d\n" % (mtype, tmdb, seasons, u["id"]))
        return self.reply(201, request_json(r))

    def log_message(self, fmt, *a):
        if args.verbose:
            sys.stderr.write("fake-seerr: " + fmt % a + "\n")


def png(w, h, top, bottom):
    """A vertical gradient as PNG bytes."""
    rows = []
    for y in range(h):
        t = y / max(1, h - 1)
        c = bytes(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        rows.append(b"\0" + c * w)
    raw = zlib.compress(b"".join(rows), 6)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", raw) + chunk(b"IEND", b""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=5055)
    parser.add_argument("--vapid", default="fake-seerr-push-key", help="web push key (tells installs apart)")
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--jellyfin", default="http://127.0.0.1:8097")
    parser.add_argument("--approve-after", type=float, default=6, help="seconds until a request is approved")
    parser.add_argument("--download-seconds", type=float, default=30, help="seconds an approved request downloads")
    parser.add_argument("--auto-approve", action="store_true", help="new users' requests are approved at once")
    parser.add_argument("--movie-quota", type=int, default=0, help="movie requests per 7 days (0: no limit)")
    parser.add_argument("--no-request", action="store_true", help="new users may not request")
    parser.add_argument("--no-partial", action="store_true", help="shows can only be requested whole")
    parser.add_argument("--expire-after", type=float, default=0, help="sessions expire after S seconds")
    parser.add_argument("--import-user", action="store_true",
                        help="the fake Jellyfin user has a Seerr account before signing in")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()
    args.jellyfin = args.jellyfin.rstrip("/")
    seed()
    ThreadingHTTPServer((args.bind, args.port), Handler).serve_forever()
