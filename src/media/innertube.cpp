#include "media/innertube.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "media/media_url.h"

namespace mt::media {

using nlohmann::json;

namespace innertube {

const Client kWebClient = {
    "WEB",
    "1",
    "2.20261203.03.00",
    "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0",
    "en",
    "US",
};

const Client kTvClient = {
    "TVHTML5",
    "7",
    "7.20261202.16.00",
    "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version",
    "en",
    "US",
};

namespace {

const json* at(const json& j, std::initializer_list<const char*> path) {
  const json* p = &j;
  for (const char* k : path) {
    if (!p->is_object()) return nullptr;
    auto it = p->find(k);
    if (it == p->end()) return nullptr;
    p = &*it;
  }
  return p;
}

std::string str(const json& j, std::initializer_list<const char*> path) {
  const json* p = at(j, path);
  return p && p->is_string() ? p->get<std::string>() : std::string();
}

// YouTube text: {"simpleText"}, {"runs": [{"text"}...]} or {"content"}.
std::string text(const json* p) {
  if (!p) return {};
  if (p->is_string()) return p->get<std::string>();
  if (!p->is_object()) return {};
  if (auto s = p->find("simpleText"); s != p->end() && s->is_string()) return s->get<std::string>();
  if (auto c = p->find("content"); c != p->end() && c->is_string()) return c->get<std::string>();
  std::string out;
  if (auto r = p->find("runs"); r != p->end() && r->is_array())
    for (auto& run : *r)
      if (run.is_object()) out += run.value("text", "");
  return out;
}

std::string text(const json& j, std::initializer_list<const char*> path) { return text(at(j, path)); }

std::string absolute(std::string url) {
  if (url.rfind("//", 0) == 0) url = "https:" + url;
  return url.rfind("https://", 0) == 0 ? url : std::string();
}

// The thumbnail list as (width, url), from {"thumbnails": [...]} or
// {"sources": [...]}.
std::vector<std::pair<int, std::string>> images(const json* p) {
  std::vector<std::pair<int, std::string>> out;
  if (!p || !p->is_object()) return out;
  for (const char* key : {"thumbnails", "sources"}) {
    auto list = p->find(key);
    if (list == p->end() || !list->is_array()) continue;
    for (auto& t : *list) {
      if (!t.is_object()) continue;
      std::string u = absolute(t.value("url", ""));
      int w = t.contains("width") && t["width"].is_number() ? t["width"].get<int>() : 0;
      if (!u.empty()) out.push_back({w, u});
    }
  }
  return out;
}

// Cards are drawn about 400 px wide: the smallest at least that wide, else
// the largest.
std::string cardImage(const std::vector<std::pair<int, std::string>>& v) {
  std::string best, largest;
  int bestW = 1 << 30, largestW = -1;
  for (auto& [w, u] : v) {
    if (w >= 400 && w < bestW) bestW = w, best = u;
    if (w > largestW) largestW = w, largest = u;
  }
  return best.empty() ? largest : best;
}

std::string largestImage(const std::vector<std::pair<int, std::string>>& v) {
  std::string largest;
  int largestW = -1;
  for (auto& [w, u] : v)
    if (w > largestW) largestW = w, largest = u;
  return largest;
}

ImageRef webImage(const std::string& url, ImageKind kind) {
  if (url.empty()) return {};
  return {"web", kind, url, 0};
}

// The browse id behind a tap (a channel link), anywhere under `j`.
std::string browseIdIn(const json& j) {
  if (j.is_object()) {
    if (auto b = j.find("browseEndpoint"); b != j.end() && b->is_object()) {
      std::string id = b->value("browseId", "");
      if (!id.empty()) return id;
    }
    for (auto& [k, v] : j.items())
      if (std::string id = browseIdIn(v); !id.empty()) return id;
  } else if (j.is_array()) {
    for (auto& v : j)
      if (std::string id = browseIdIn(v); !id.empty()) return id;
  }
  return {};
}

bool endsWith(const std::string& s, const char* tail) {
  size_t n = std::strlen(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

bool isPublished(const std::string& s) {
  return s.find(" ago") != std::string::npos || s.rfind("Streamed", 0) == 0 || s.rfind("Premiere", 0) == 0 ||
         s.rfind("Scheduled", 0) == 0;
}

void fillVideoBasics(Item& it, const std::string& videoId) {
  it.id = "yt:" + videoId;
  it.kind = ItemKind::Video;
  it.webUrl = youtubeWatchUrl(videoId);
  it.primaryAspect = 16.f / 9.f;
}

// Old style renderers: videoRenderer (search), compactVideoRenderer and
// gridVideoRenderer (older related and channel lists).
bool parseVideoRenderer(const json& v, Item& it) {
  std::string id = v.value("videoId", "");
  if (id.empty()) return false;
  fillVideoBasics(it, id);
  it.name = text(v, {"title"});
  auto thumbs = images(at(v, {"thumbnail"}));
  it.thumb = webImage(cardImage(thumbs), ImageKind::Thumb);
  std::string big = largestImage(thumbs);
  if (big != it.thumb.tag) it.backdrop = webImage(big, ImageKind::Backdrop);
  for (const char* k : {"ownerText", "longBylineText", "shortBylineText"}) {
    if (!it.channel.empty()) break;
    it.channel = text(v, {k});
    if (const json* o = at(v, {k})) it.channelId = browseIdIn(*o);
  }
  it.runtime = parseClock(text(v, {"lengthText"}));
  it.views = text(v, {"shortViewCountText"});
  if (it.views.empty()) it.views = text(v, {"viewCountText"});
  it.published = text(v, {"publishedTimeText"});
  for (const char* k : {"channelThumbnailSupportedRenderers", "channelThumbnail", "avatar"})
    if (const json* c = at(v, {k}); c && !it.channelThumb.valid()) {
      // The avatar sits a few levels down in each variant.
      std::vector<std::pair<int, std::string>> found;
      std::function<void(const json&)> walk = [&](const json& j) {
        if (!found.empty()) return;
        if (j.is_object()) {
          auto f = images(&j);
          if (!f.empty()) {
            found = f;
            return;
          }
          for (auto& [kk, vv] : j.items()) walk(vv);
        } else if (j.is_array()) {
          for (auto& vv : j) walk(vv);
        }
      };
      walk(*c);
      it.channelThumb = webImage(largestImage(found), ImageKind::Primary);
    }
  if (it.runtime <= 0) {
    // Live now: no length, a LIVE badge.
    std::string all = v.dump();
    if (all.find("BADGE_STYLE_TYPE_LIVE_NOW") != std::string::npos || all.find("\"LIVE\"") != std::string::npos)
      it.published = "Live";
  }
  return !it.name.empty();
}

// The newer lockup (related videos, channel grids).
bool parseLockup(const json& l, Item& it) {
  if (l.value("contentType", "") != "LOCKUP_CONTENT_TYPE_VIDEO") return false;
  std::string id = l.value("contentId", "");
  if (id.empty()) return false;
  fillVideoBasics(it, id);
  const json* meta = at(l, {"metadata", "lockupMetadataViewModel"});
  if (!meta) return false;
  it.name = text(*meta, {"title"});
  auto thumbs = images(at(l, {"contentImage", "thumbnailViewModel", "image"}));
  it.thumb = webImage(cardImage(thumbs), ImageKind::Thumb);
  std::string big = largestImage(thumbs);
  if (big != it.thumb.tag) it.backdrop = webImage(big, ImageKind::Backdrop);
  // Length: a badge on the picture ("19:22", or "LIVE").
  std::function<void(const json&)> badges = [&](const json& j) {
    if (j.is_object()) {
      if (auto b = j.find("thumbnailBadgeViewModel"); b != j.end() && b->is_object()) {
        std::string t = b->value("text", "");
        double s = parseClock(t);
        if (s > 0 && it.runtime <= 0) it.runtime = s;
        if (t == "LIVE") it.published = "Live";
        return;
      }
      for (auto& [k, v] : j.items()) badges(v);
    } else if (j.is_array()) {
      for (auto& v : j) badges(v);
    }
  };
  if (const json* img = at(l, {"contentImage"})) badges(*img);
  if (const json* avatar = at(*meta, {"image", "decoratedAvatarViewModel"})) {
    it.channelThumb = webImage(largestImage(images(at(*avatar, {"avatar", "avatarViewModel", "image"}))),
                               ImageKind::Primary);
    it.channelId = browseIdIn(*avatar);
  }
  // Rows of short parts: the channel, then "15M" (views) and "3mo ago".
  const json* rows = at(*meta, {"metadata", "contentMetadataViewModel", "metadataRows"});
  if (rows && rows->is_array())
    for (auto& row : *rows) {
      const json* parts = at(row, {"metadataParts"});
      if (!parts || !parts->is_array()) continue;
      for (auto& part : *parts) {
        std::string t = text(part, {"text"});
        std::string label = part.value("accessibilityLabel", "");
        if (t.empty()) continue;
        if (endsWith(t, "views") || endsWith(t, "view") || endsWith(t, "watching") ||
            label.find(" view") != std::string::npos) {
          it.views = endsWith(t, "views") || endsWith(t, "view") || endsWith(t, "watching") ? t : t + " views";
        } else if (isPublished(t)) {
          it.published = t;
        } else if (it.channel.empty() && it.views.empty()) {
          it.channel = t;
          if (it.channelId.empty()) it.channelId = browseIdIn(part);
        }
      }
    }
  return !it.name.empty();
}

// A channel from the header model (search's channel card, a channel page).
bool parsePageHeader(const json& h, Item& it) {
  it.kind = ItemKind::Channel;
  it.name = text(h, {"title", "dynamicTextViewModel", "text"});
  if (it.name.empty()) it.name = text(h, {"title"});
  const json* image = at(h, {"image"});
  if (image) {
    std::vector<std::pair<int, std::string>> found = images(at(*image, {"decoratedAvatarViewModel", "avatar", "avatarViewModel", "image"}));
    if (found.empty()) found = images(at(*image, {"contentPreviewImageViewModel", "image"}));
    it.primary = webImage(largestImage(found), ImageKind::Primary);
    it.primaryAspect = 1;
  }
  if (const json* banner = at(h, {"banner", "imageBannerViewModel", "image"}))
    it.backdrop = webImage(largestImage(images(banner)), ImageKind::Backdrop);
  if (const json* t = at(h, {"title"})) {
    std::string id = browseIdIn(*t);
    if (!id.empty()) it.channelId = id;
  }
  if (it.channelId.empty() && image) it.channelId = browseIdIn(*image);
  const json* rows = at(h, {"metadata", "contentMetadataViewModel", "metadataRows"});
  if (rows && rows->is_array())
    for (auto& row : *rows) {
      const json* parts = at(row, {"metadataParts"});
      if (!parts || !parts->is_array()) continue;
      for (auto& part : *parts) {
        std::string t = text(part, {"text"});
        if (t.find("subscriber") != std::string::npos) it.views = t;
        else if (t.find("video") != std::string::npos) it.published = t;
        else if (t.rfind("@", 0) == 0) it.tagline = t;  // the handle
      }
    }
  if (it.channelId.empty() && rows) it.channelId = browseIdIn(*rows);
  if (!it.channelId.empty()) it.id = youtubeChannelItemId(it.channelId);
  it.channel = it.name;
  return !it.name.empty();
}

bool parseChannelRenderer(const json& c, Item& it) {
  it.kind = ItemKind::Channel;
  it.channelId = c.value("channelId", "");
  it.name = text(c, {"title"});
  it.primary = webImage(largestImage(images(at(c, {"thumbnail"}))), ImageKind::Primary);
  it.primaryAspect = 1;
  // Newer answers put the handle where the subscribers were.
  for (const char* k : {"subscriberCountText", "videoCountText"}) {
    std::string t = text(c, {k});
    if (t.find("subscriber") != std::string::npos) it.views = t;
    else if (t.find("video") != std::string::npos) it.published = t;
    else if (t.rfind("@", 0) == 0) it.tagline = t;
  }
  it.overview = text(c, {"descriptionSnippet"});
  if (it.channelId.empty()) return false;
  it.id = youtubeChannelItemId(it.channelId);
  it.channel = it.name;
  return !it.name.empty();
}

std::string tokenOf(const json& c) {
  std::string t = str(c, {"continuationEndpoint", "continuationCommand", "token"});
  if (t.empty()) t = str(c, {"button", "buttonRenderer", "command", "continuationCommand", "token"});
  return t;
}

// Walks `j` for videos, channels and the continuation token. Shorts,
// playlists, menus and shelves of other things are skipped.
void collect(const json& j, std::vector<Item>& out, std::set<std::string>& seen, std::string& more) {
  if (j.is_array()) {
    for (auto& v : j) collect(v, out, seen, more);
    return;
  }
  if (!j.is_object()) return;
  auto add = [&](Item&& it) {
    if (it.id.empty() || seen.count(it.id)) return;
    seen.insert(it.id);
    out.push_back(std::move(it));
  };
  for (auto& [k, v] : j.items()) {
    if (k == "videoRenderer" || k == "compactVideoRenderer" || k == "gridVideoRenderer") {
      Item it;
      if (parseVideoRenderer(v, it)) add(std::move(it));
    } else if (k == "lockupViewModel") {
      Item it;
      if (parseLockup(v, it)) add(std::move(it));
    } else if (k == "channelRenderer") {
      Item it;
      if (parseChannelRenderer(v, it)) add(std::move(it));
    } else if (k == "officialCardViewModel") {
      Item it;
      if (const json* h = at(v, {"header", "pageHeaderViewModel"}); h && parsePageHeader(*h, it)) add(std::move(it));
    } else if (k == "continuationItemRenderer") {
      std::string t = tokenOf(v);
      if (!t.empty()) more = t;
    } else if (k == "shortsLockupViewModel" || k == "reelItemRenderer" || k == "reelShelfRenderer" ||
               k == "gridShelfViewModel" || k == "playlistRenderer" || k == "radioRenderer" || k == "menu" ||
               k == "menuRenderer" || k == "menuButton" || k == "horizontalCardListRenderer" ||
               k == "searchPyvRenderer" || k == "adSlotRenderer" || k == "promotedSparklesWebRenderer") {
      continue;
    } else if (v.is_object() || v.is_array()) {
      collect(v, out, seen, more);
    }
  }
}

json parse(const std::string& body) { return json::parse(body, nullptr, false); }

bool flag(const json* j, const char* key) {
  if (!j || !j->is_object()) return false;
  auto it = j->find(key);
  return it != j->end() && it->is_boolean() && it->get<bool>();
}

std::string trimmed(std::string s) {
  size_t a = s.find_first_not_of(" \t\n");
  if (a == std::string::npos) return {};
  size_t b = s.find_last_not_of(" \t\n");
  return s.substr(a, b - a + 1);
}

// The first continuation token under `j`.
std::string continuationIn(const json& j) {
  if (j.is_object()) {
    if (auto c = j.find("continuationItemRenderer"); c != j.end() && c->is_object()) return tokenOf(*c);
    for (auto& [k, v] : j.items())
      if (std::string t = continuationIn(v); !t.empty()) return t;
  } else if (j.is_array()) {
    for (auto& v : j)
      if (std::string t = continuationIn(v); !t.empty()) return t;
  }
  return {};
}

// Sort choices (Top, Newest) from the first sortFilterSubMenuRenderer
// under `j`.
void sortsIn(const json& j, std::vector<YtSort>& out) {
  if (!out.empty()) return;
  if (j.is_object()) {
    if (auto m = j.find("sortFilterSubMenuRenderer"); m != j.end() && m->is_object()) {
      const json* items = at(*m, {"subMenuItems"});
      if (items && items->is_array())
        for (auto& x : *items) {
          if (!x.is_object()) continue;
          YtSort s;
          s.label = text(x, {"title"});
          s.selected = flag(&x, "selected");
          s.token = str(x, {"serviceEndpoint", "continuationCommand", "token"});
          if (s.token.empty()) s.token = str(x, {"continuation", "reloadContinuationData", "continuation"});
          if (!s.label.empty() && !s.token.empty()) out.push_back(s);
        }
      return;
    }
    for (auto& [k, v] : j.items()) sortsIn(v, out);
  } else if (j.is_array()) {
    for (auto& v : j) sortsIn(v, out);
  }
}

// A message's words without its "Learn more" link.
std::string messageText(const json& m) {
  std::string out;
  const json* runs = at(m, {"text", "runs"});
  if (runs && runs->is_array()) {
    for (auto& r : *runs)
      if (r.is_object() && !r.contains("navigationEndpoint")) out += r.value("text", "");
  } else {
    out = text(m, {"text"});
  }
  return trimmed(out);
}

// Where the comments start, anywhere in a `next` answer: the comments
// panel (count, sorts, first page) or the comments section under the
// video (first page, or a message when they are off).
void commentsInfo(const json& j, YtCommentsInfo& out) {
  std::string panelToken, sectionToken;
  std::function<void(const json&)> walk = [&](const json& x) {
    if (x.is_array()) {
      for (auto& v : x) walk(v);
      return;
    }
    if (!x.is_object()) return;
    for (auto& [k, v] : x.items()) {
      if (!v.is_object() && !v.is_array()) continue;
      if (k == "engagementPanelSectionListRenderer" && v.is_object()) {
        std::string id = v.value("panelIdentifier", "");
        if (id.empty()) id = v.value("targetId", "");
        if (id != "engagement-panel-comments-section") continue;
        if (const json* h = at(v, {"header", "engagementPanelTitleHeaderRenderer"})) {
          std::string c = trimmed(text(*h, {"contextualInfo"}));
          if (!c.empty()) out.count = c;
          sortsIn(*h, out.sorts);
        }
        if (const json* c = at(v, {"content"})) panelToken = continuationIn(*c);
        continue;
      }
      if (k == "itemSectionRenderer" && v.is_object() && v.value("sectionIdentifier", "") == "comment-item-section") {
        if (sectionToken.empty()) sectionToken = continuationIn(v);
        std::function<void(const json&)> msg = [&](const json& y) {
          if (y.is_object()) {
            if (auto m = y.find("messageRenderer"); m != y.end() && m->is_object()) {
              out.message = messageText(*m);
              return;
            }
            for (auto& [kk, vv] : y.items()) msg(vv);
          } else if (y.is_array()) {
            for (auto& vv : y) msg(vv);
          }
        };
        msg(v);
        continue;
      }
      if (k == "commentsEntryPointHeaderRenderer" && v.is_object() && out.count.empty())
        out.count = trimmed(text(v, {"commentCount"}));
      walk(v);
    }
  };
  walk(j);
  for (auto& s : out.sorts)
    if (s.selected) out.token = s.token;
  if (out.token.empty()) out.token = panelToken.empty() ? sectionToken : panelToken;
}

// A comment from the view model and the entities it points at.
bool commentFromViewModel(const json& vm, const std::map<std::string, const json*>& ents, YtComment& c) {
  auto e = ents.find(vm.value("commentKey", ""));
  if (e == ents.end()) return false;
  const json* p = at(*e->second, {"commentEntityPayload"});
  if (!p) return false;
  const json* props = at(*p, {"properties"});
  const json* author = at(*p, {"author"});
  const json* toolbar = at(*p, {"toolbar"});
  c.id = props ? str(*props, {"commentId"}) : std::string();
  if (c.id.empty()) c.id = vm.value("commentId", "");
  if (props) {
    c.text = text(*props, {"content"});
    c.published = str(*props, {"publishedTime"});
  }
  if (author) {
    c.author = str(*author, {"displayName"});
    c.authorId = str(*author, {"channelId"});
    c.avatar = webImage(absolute(str(*author, {"avatarThumbnailUrl"})), ImageKind::Primary);
    c.verified = flag(author, "isVerified");
    c.byCreator = flag(author, "isCreator");
  }
  if (toolbar) {
    c.likes = trimmed(str(*toolbar, {"likeCountNotliked"}));
    c.replies = trimmed(str(*toolbar, {"replyCount"}));
  }
  if (c.likes == "0") c.likes.clear();
  if (c.replies == "0") c.replies.clear();
  c.pinned = vm.value("pinnedText", "");
  std::string stateKey = vm.value("toolbarStateKey", "");
  if (stateKey.empty() && props) stateKey = str(*props, {"toolbarStateKey"});
  if (auto s = ents.find(stateKey); s != ents.end()) {
    if (str(*s->second, {"engagementToolbarStateEntityPayload", "heartState"}) == "TOOLBAR_HEART_STATE_HEARTED") {
      // "❤ by @name"
      std::string tip = toolbar ? str(*toolbar, {"heartActiveTooltip"}) : std::string();
      size_t by = tip.find("by ");
      c.heart = by != std::string::npos ? tip.substr(by + 3) : std::string("the creator");
    }
  }
  return !c.id.empty() || !c.text.empty();
}

// The older shape: everything in one commentRenderer.
bool commentFromRenderer(const json& r, YtComment& c) {
  c.id = r.value("commentId", "");
  c.author = trimmed(text(r, {"authorText"}));
  c.authorId = str(r, {"authorEndpoint", "browseEndpoint", "browseId"});
  c.avatar = webImage(largestImage(images(at(r, {"authorThumbnail"}))), ImageKind::Primary);
  c.text = text(r, {"contentText"});
  c.published = text(r, {"publishedTimeText"});
  c.likes = trimmed(text(r, {"voteCount"}));
  if (const json* n = at(r, {"replyCount"}); n && n->is_number() && n->get<double>() > 0)
    c.replies = std::to_string(n->get<int64_t>());
  c.pinned = trimmed(text(r, {"pinnedCommentBadge", "pinnedCommentBadgeRenderer", "label"}));
  if (flag(at(r, {"actionButtons", "commentActionButtonsRenderer", "creatorHeart", "creatorHeartRenderer"}), "isHearted"))
    c.heart = "the creator";
  c.byCreator = flag(&r, "authorIsChannelOwner");
  c.verified = r.contains("authorCommentBadge");
  return !c.id.empty() || !c.text.empty();
}

// ---------------------------------------------------------------- TV layouts

bool isViews(const std::string& t) {
  return endsWith(t, "views") || endsWith(t, "view") || endsWith(t, "watching");
}

// A separator: a bullet, a middle dot, or spaces (no-break ones too).
bool isBullet(const std::string& t) {
  std::string rest;
  for (size_t i = 0; i < t.size(); ++i) {
    if (t[i] == ' ') continue;
    if (t.compare(i, 2, "\xC2\xA0") == 0) {
      ++i;
      continue;
    }
    rest += t[i];
  }
  return rest.empty() || rest == "\xE2\x80\xA2" || rest == "\xC2\xB7";
}

// A bare count ("26M", "1.2K", "999"): compact tiles leave out "views".
bool isCount(const std::string& t) {
  if (t.empty() || !std::isdigit(static_cast<unsigned char>(t[0]))) return false;
  size_t i = 0;
  while (i < t.size() && (std::isdigit(static_cast<unsigned char>(t[i])) || t[i] == '.' || t[i] == ',')) ++i;
  return i == t.size() || (i + 1 == t.size() && (t[i] == 'K' || t[i] == 'M' || t[i] == 'B'));
}

// The texts of a tile's lines: lines[i] holds (text, the item it came from).
std::vector<std::vector<std::pair<std::string, const json*>>> tileLines(const json* lines) {
  std::vector<std::vector<std::pair<std::string, const json*>>> out;
  if (!lines || !lines->is_array()) return out;
  for (auto& l : *lines) {
    const json* items = at(l, {"lineRenderer", "items"});
    if (!items || !items->is_array()) continue;
    std::vector<std::pair<std::string, const json*>> parts;
    for (auto& i : *items) {
      const json* li = at(i, {"lineItemRenderer"});
      if (!li) continue;
      std::string t = trimmed(text(*li, {"text"}));
      if (!isBullet(t)) parts.push_back({t, li});
    }
    out.push_back(std::move(parts));
  }
  return out;
}

void joinPart(std::string& to, const std::string& part) {
  if (part.empty()) return;
  to += (to.empty() ? "" : "  \xC2\xB7  ") + part;
}

// A channel id ("UC" and 22 more) under `j`, from any browse endpoint.
std::string channelIdIn(const json& j) {
  std::string found;
  std::function<void(const json&)> walk = [&](const json& x) {
    if (!found.empty()) return;
    if (x.is_object()) {
      if (auto b = x.find("browseEndpoint"); b != x.end() && b->is_object()) {
        std::string id = b->value("browseId", "");
        if (id.size() == 24 && id.rfind("UC", 0) == 0) {
          found = id;
          return;
        }
      }
      for (auto& [k, v] : x.items()) walk(v);
    } else if (x.is_array()) {
      for (auto& v : x) walk(v);
    }
  };
  walk(j);
  return found;
}

// A tile (tileRenderer): a video, a playlist or a channel. Shorts and other
// kinds give false.
bool parseTile(const json& t, Item& it) {
  std::string type = t.value("contentType", "");
  const json* hdr = at(t, {"header", "tileHeaderRenderer"});
  const json* meta = at(t, {"metadata", "tileMetadataRenderer"});
  const json* overlays = hdr ? at(*hdr, {"thumbnailOverlays"}) : nullptr;
  // Large tiles carry their words over the picture.
  if (!meta && overlays && overlays->is_array())
    for (auto& o : *overlays)
      if (const json* m = at(o, {"tileMetadataRenderer"})) {
        meta = m;
        break;
      }
  if (!meta) return false;
  std::string title = text(*meta, {"title"});
  auto thumbs = images(hdr ? at(*hdr, {"thumbnail"}) : nullptr);
  auto lines = tileLines(at(*meta, {"lines"}));
  std::string id = t.value("contentId", "");
  if (type == "TILE_CONTENT_TYPE_VIDEO") {
    if (id.empty()) id = str(t, {"onSelectCommand", "watchEndpoint", "videoId"});
    if (id.empty()) return false;
    fillVideoBasics(it, id);
    it.name = title;
    it.thumb = webImage(cardImage(thumbs), ImageKind::Thumb);
    std::string big = largestImage(thumbs);
    if (big != it.thumb.tag) it.backdrop = webImage(big, ImageKind::Backdrop);
    for (size_t i = 0; i < lines.size(); ++i)
      for (auto& [p, src] : lines[i]) {
        if (isViews(p)) it.views = p;
        else if (isPublished(p)) it.published = p;
        else if (isCount(p) && it.views.empty()) it.views = p + " views";
        else if (i == 0 && it.channel.empty()) {
          it.channel = p;
          it.channelId = channelIdIn(*src);
        }
      }
    if (it.channelId.empty())
      if (const json* menu = at(t, {"onLongPressCommand"})) it.channelId = channelIdIn(*menu);
    double percent = 0;
    if (overlays && overlays->is_array())
      for (auto& o : *overlays) {
        if (const json* s = at(o, {"thumbnailOverlayTimeStatusRenderer"})) {
          std::string l = trimmed(text(*s, {"text"}));
          if (s->value("style", "") == "LIVE" || l == "LIVE") it.published = "Live";
          else if (double c = parseClock(l); c > 0) it.runtime = c;
        }
        if (const json* r = at(o, {"thumbnailOverlayResumePlaybackRenderer", "percentDurationWatched"});
            r && r->is_number())
          percent = r->get<double>();
      }
    // YouTube's resume point, for the card's bar and Resume.
    if (percent > 0 && it.runtime > 0) {
      it.user.playedPercent = percent;
      it.user.position = it.runtime * percent / 100;
      it.user.played = percent >= 100;
    }
    return !it.name.empty();
  }
  if (type == "TILE_CONTENT_TYPE_PLAYLIST") {
    if (id.empty()) {
      id = str(t, {"onSelectCommand", "browseEndpoint", "browseId"});
      if (id.rfind("VL", 0) == 0) id = id.substr(2);
    }
    if (id.empty()) return false;
    it.id = youtubePlaylistItemId(id);
    it.kind = ItemKind::Playlist;
    it.name = title;
    it.thumb = webImage(cardImage(thumbs), ImageKind::Thumb);
    it.primaryAspect = 16.f / 9.f;
    for (size_t i = 0; i < lines.size(); ++i)
      for (auto& [p, src] : lines[i]) {
        bool count = p.find("video") != std::string::npos || p.find("song") != std::string::npos;
        if (!count && i == 0 && it.channel.empty()) {
          it.channel = p;
          it.channelId = channelIdIn(*src);
        } else {
          joinPart(it.views, p);
        }
      }
    return !it.name.empty();
  }
  if (type == "TILE_CONTENT_TYPE_CHANNEL") {
    if (id.empty()) id = channelIdIn(t);
    if (id.empty()) return false;
    it.kind = ItemKind::Channel;
    it.channelId = id;
    it.id = youtubeChannelItemId(id);
    it.name = title;
    it.channel = title;
    it.primary = webImage(largestImage(thumbs), ImageKind::Primary);
    it.primaryAspect = 1;
    for (auto& l : lines)
      for (auto& [p, src] : l) {
        if (p.find("subscriber") != std::string::npos) it.views = p;
        else if (p.rfind("@", 0) == 0) it.tagline = p;
      }
    return !it.name.empty();
  }
  return false;
}

// The next part of a TV list: the section list's, the grid's or the
// playlist's, never one shelf's (that only scrolls the shelf sideways).
int tvListRank(const std::string& key) {
  if (key == "sectionListRenderer" || key == "sectionListContinuation" || key == "playlistVideoListRenderer" ||
      key == "playlistVideoListContinuation")
    return 2;
  if (key == "gridRenderer" || key == "gridContinuation") return 1;
  return 0;
}

std::string nextToken(const json& continuations) {
  if (!continuations.is_array()) return {};
  for (auto& c : continuations) {
    std::string t = str(c, {"nextContinuationData", "continuation"});
    if (t.empty()) t = str(c, {"reloadContinuationData", "continuation"});
    if (!t.empty()) return t;
  }
  return {};
}

struct TvWalk {
  std::vector<Item>* out;
  std::set<std::string> seen;
  std::string more;
  int rank = 0;

  void add(Item&& it) {
    if (it.id.empty() || seen.count(it.id)) return;
    seen.insert(it.id);
    out->push_back(std::move(it));
  }

  void walk(const json& j, const std::string& parent) {
    if (j.is_array()) {
      for (auto& v : j) walk(v, parent);
      return;
    }
    if (!j.is_object()) return;
    for (auto& [k, v] : j.items()) {
      if (k == "tileRenderer") {
        Item it;
        if (parseTile(v, it)) add(std::move(it));
      } else if (k == "gridVideoRenderer" || k == "videoRenderer" || k == "compactVideoRenderer") {
        Item it;
        if (parseVideoRenderer(v, it)) add(std::move(it));
      } else if (k == "continuations") {
        int r = tvListRank(parent);
        std::string t = nextToken(v);
        if (r > rank && !t.empty()) {
          rank = r;
          more = t;
        }
      } else if (k == "continuationItemRenderer") {
        std::string t = tokenOf(v);
        if (rank < 2 && !t.empty()) {
          rank = 2;
          more = t;
        }
      } else if (k == "adSlotRenderer" || k == "onLongPressCommand" || k == "menu" || k == "menuRenderer" ||
                 k == "leftColumn" || k == "responseContext" || k == "frameworkUpdates") {
        continue;
      } else if (v.is_object() || v.is_array()) {
        walk(v, k);
      }
    }
  }
};

int base64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+' || c == '-') return 62;
  if (c == '/' || c == '_') return 63;
  return -1;
}

std::string percentDecode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size()) {
      out += char(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

json context(const std::string& visitor) {
  json c = {{"clientName", kWebClient.name},
            {"clientVersion", kWebClient.version},
            {"hl", kWebClient.hl},
            {"gl", kWebClient.gl}};
  if (!visitor.empty()) c["visitorData"] = visitor;
  return {{"client", c}};
}

json tvContext() {
  json c = {{"clientName", kTvClient.name},
            {"clientVersion", kTvClient.version},
            {"hl", kTvClient.hl},
            {"gl", kTvClient.gl},
            {"tvAppInfo", {{"appQuality", "TV_APP_QUALITY_FULL_ANIMATION"}, {"zylonLeftNav", true}}},
            {"webpSupport", false},
            {"animatedWebpSupport", true}};
  return {{"client", c}, {"user", {{"enableSafetyMode", false}}}};
}

}  // namespace

const std::string& base() {
  static const std::string b = [] {
    const char* e = std::getenv("MANATEE_YOUTUBE_URL");
    std::string s = e && *e ? e : "https://www.youtube.com";
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
  }();
  return b;
}

std::string endpointUrl(const std::string& endpoint) { return base() + "/youtubei/v1/" + endpoint + "?prettyPrint=false"; }

std::vector<std::string> headers(const std::string& visitor) {
  std::vector<std::string> h = {
      "Content-Type: application/json",
      std::string("X-YouTube-Client-Name: ") + kWebClient.id,
      std::string("X-YouTube-Client-Version: ") + kWebClient.version,
      std::string("User-Agent: ") + kWebClient.userAgent,
      "Origin: https://www.youtube.com",
  };
  if (!visitor.empty()) h.push_back("X-Goog-Visitor-Id: " + visitor);
  return h;
}

std::string searchBody(const std::string& query, const std::string& visitor) {
  return json{{"context", context(visitor)}, {"query", query}}.dump();
}

std::string nextBody(const std::string& videoId, const std::string& visitor) {
  return json{{"context", context(visitor)}, {"videoId", videoId}}.dump();
}

std::string browseBody(const std::string& browseId, const std::string& params, const std::string& visitor) {
  json b = {{"context", context(visitor)}, {"browseId", browseId}};
  if (!params.empty()) b["params"] = params;
  return b.dump();
}

std::string continuationBody(const std::string& token, const std::string& visitor) {
  return json{{"context", context(visitor)}, {"continuation", token}}.dump();
}

std::string visitorData(const std::string& body) {
  json j = parse(body);
  return j.is_object() ? str(j, {"responseContext", "visitorData"}) : std::string();
}

bool parseSearch(const std::string& body, YtFeed& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  std::set<std::string> seen;
  if (const json* c = at(j, {"contents"})) collect(*c, out.items, seen, out.more);
  // A continuation answer given to the search parser still reads.
  for (const char* k : {"onResponseReceivedCommands", "onResponseReceivedActions"})
    if (const json* c = at(j, {k})) collect(*c, out.items, seen, out.more);
  return true;
}

bool parseMore(const std::string& body, YtFeed& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  std::set<std::string> seen;
  for (const char* k : {"onResponseReceivedCommands", "onResponseReceivedActions", "onResponseReceivedEndpoints"})
    if (const json* c = at(j, {k})) collect(*c, out.items, seen, out.more);
  // Old style: continuationContents.
  if (const json* c = at(j, {"continuationContents"})) collect(*c, out.items, seen, out.more);
  return true;
}

bool parseNext(const std::string& body, YtVideoPage& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  const json* results = at(j, {"contents", "twoColumnWatchNextResults"});
  if (!results) return false;
  std::string videoId = str(j, {"currentVideoEndpoint", "watchEndpoint", "videoId"});
  Item& v = out.video;
  if (!videoId.empty()) fillVideoBasics(v, videoId);
  Item& ch = out.channel;
  ch.kind = ItemKind::Channel;
  const json* contents = at(*results, {"results", "results", "contents"});
  if (contents && contents->is_array())
    for (auto& c : *contents) {
      if (const json* p = at(c, {"videoPrimaryInfoRenderer"})) {
        v.name = text(*p, {"title"});
        v.views = text(*p, {"viewCount", "videoViewCountRenderer", "viewCount"});
        if (v.views.empty()) v.views = text(*p, {"viewCount", "videoViewCountRenderer", "shortViewCount"});
        v.published = text(*p, {"dateText"});
        if (v.published.empty()) v.published = text(*p, {"relativeDateText"});
      }
      if (const json* s = at(c, {"videoSecondaryInfoRenderer"})) {
        if (const json* o = at(*s, {"owner", "videoOwnerRenderer"})) {
          ch.name = text(*o, {"title"});
          if (const json* t = at(*o, {"title"})) ch.channelId = browseIdIn(*t);
          if (ch.channelId.empty()) ch.channelId = browseIdIn(*o);
          ch.primary = webImage(largestImage(images(at(*o, {"thumbnail"}))), ImageKind::Primary);
          ch.primaryAspect = 1;
          ch.views = text(*o, {"subscriberCountText"});
        }
        v.overview = text(*s, {"attributedDescription"});
        if (v.overview.empty()) v.overview = text(*s, {"description"});
      }
    }
  if (!ch.channelId.empty()) ch.id = youtubeChannelItemId(ch.channelId);
  ch.channel = ch.name;
  v.channel = ch.name;
  v.channelId = ch.channelId;
  v.channelThumb = ch.primary;
  if (!videoId.empty()) {
    v.thumb = webImage("https://i.ytimg.com/vi/" + videoId + "/hqdefault.jpg", ImageKind::Thumb);
  }
  std::set<std::string> seen;
  if (!videoId.empty()) seen.insert(v.id);
  if (const json* sec = at(*results, {"secondaryResults"})) collect(*sec, out.related, seen, out.more);
  commentsInfo(j, out.comments);
  return !v.id.empty();
}

bool parseChannel(const std::string& body, YtChannelPage& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  Item& ch = out.channel;
  if (const json* h = at(j, {"header", "pageHeaderRenderer", "content", "pageHeaderViewModel"})) parsePageHeader(*h, ch);
  if (const json* m = at(j, {"metadata", "channelMetadataRenderer"})) {
    if (ch.name.empty()) ch.name = m->value("title", "");
    ch.overview = m->value("description", "");
    std::string id = m->value("externalId", "");
    if (!id.empty()) ch.channelId = id;
    if (!ch.primary.valid())
      ch.primary = webImage(largestImage(images(at(*m, {"avatar"}))), ImageKind::Primary);
  }
  // Older header.
  if (const json* h = at(j, {"header", "c4TabbedHeaderRenderer"})) {
    if (ch.name.empty()) ch.name = text(*h, {"title"});
    if (!ch.primary.valid()) ch.primary = webImage(largestImage(images(at(*h, {"avatar"}))), ImageKind::Primary);
    if (ch.views.empty()) ch.views = text(*h, {"subscriberCountText"});
  }
  ch.kind = ItemKind::Channel;
  ch.primaryAspect = 1;
  ch.channel = ch.name;
  if (!ch.channelId.empty()) ch.id = youtubeChannelItemId(ch.channelId);
  // The selected tab's grid.
  std::set<std::string> seen;
  const json* tabs = at(j, {"contents", "twoColumnBrowseResultsRenderer", "tabs"});
  if (tabs && tabs->is_array())
    for (auto& t : *tabs) {
      const json* tr = at(t, {"tabRenderer"});
      if (!tr || !tr->value("selected", false)) continue;
      const json* content = at(*tr, {"content"});
      if (!content) continue;
      collect(*content, out.videos, seen, out.more);
      // Sort chips: chipBarViewModel (now) or feedFilterChipBarRenderer.
      std::function<void(const json&)> chips = [&](const json& x) {
        if (x.is_object()) {
          if (auto c = x.find("chipViewModel"); c != x.end() && c->is_object()) {
            YtSort s;
            s.label = c->value("text", "");
            s.selected = c->value("selected", false);
            s.token = str(*c, {"tapCommand", "innertubeCommand", "continuationCommand", "token"});
            if (!s.label.empty()) out.sorts.push_back(s);
            return;
          }
          if (auto c = x.find("chipCloudChipRenderer"); c != x.end() && c->is_object()) {
            YtSort s;
            s.label = text(*c, {"text"});
            s.selected = c->value("isSelected", false);
            s.token = str(*c, {"navigationEndpoint", "continuationCommand", "token"});
            if (!s.label.empty()) out.sorts.push_back(s);
            return;
          }
          for (auto& [k, v] : x.items()) chips(v);
        } else if (x.is_array()) {
          for (auto& v : x) chips(v);
        }
      };
      if (const json* grid = at(*content, {"richGridRenderer", "header"})) chips(*grid);
    }
  for (Item& v : out.videos)
    if (v.kind == ItemKind::Video) {
      if (v.channel.empty()) v.channel = ch.name;
      if (v.channelId.empty()) v.channelId = ch.channelId;
      if (!v.channelThumb.valid()) v.channelThumb = ch.primary;
    }
  return !ch.name.empty() || !out.videos.empty();
}

bool parseComments(const std::string& body, YtComments& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  std::map<std::string, const json*> ents;
  const json* muts = at(j, {"frameworkUpdates", "entityBatchUpdate", "mutations"});
  if (muts && muts->is_array())
    for (auto& m : *muts) {
      if (!m.is_object()) continue;
      const json* p = at(m, {"payload"});
      std::string key = m.value("entityKey", "");
      if (p && p->is_object() && !key.empty()) ents[key] = p;
    }
  std::set<std::string> seen;
  auto add = [&](YtComment&& c) {
    if (!c.id.empty() && !seen.insert(c.id).second) return;
    out.items.push_back(std::move(c));
  };
  std::function<void(const json&)> walk = [&](const json& x) {
    if (x.is_array()) {
      for (auto& v : x) walk(v);
      return;
    }
    if (!x.is_object()) return;
    for (auto& [k, v] : x.items()) {
      if (!v.is_object() && !v.is_array()) continue;
      if (k == "commentThreadRenderer" && v.is_object()) {
        YtComment c;
        const json* vm = at(v, {"commentViewModel", "commentViewModel"});
        if (!vm) vm = at(v, {"commentViewModel"});
        const json* old = at(v, {"comment", "commentRenderer"});
        bool ok = (vm && commentFromViewModel(*vm, ents, c)) || (old && commentFromRenderer(*old, c));
        if (!ok) continue;
        if (const json* r = at(v, {"replies"})) {
          c.repliesToken = continuationIn(*r);
          if (c.replies.empty()) {
            std::string t = trimmed(text(*r, {"commentRepliesRenderer", "viewReplies", "buttonRenderer", "text"}));
            c.replies = t.substr(0, t.find(' '));
          }
        }
        if (c.repliesToken.empty()) c.replies.clear();
        add(std::move(c));
      } else if (k == "commentViewModel" && v.is_object()) {
        const json* vm = v.contains("commentKey") ? &v : at(v, {"commentViewModel"});
        YtComment c;
        if (vm && commentFromViewModel(*vm, ents, c)) add(std::move(c));
      } else if (k == "commentRenderer" && v.is_object()) {
        YtComment c;
        if (commentFromRenderer(v, c)) add(std::move(c));
      } else if (k == "continuationItemRenderer" && v.is_object()) {
        std::string t = tokenOf(v);
        if (!t.empty()) out.more = t;
      } else if (k == "sortFilterSubMenuRenderer") {
        sortsIn(x, out.sorts);
      } else if (k == "commentsHeaderRenderer" && v.is_object()) {
        // Older answers count here ("1,234 Comments"); newer ones only in
        // the panel of the video's answer.
        std::string t = trimmed(text(v, {"countText"}));
        if (t.empty()) t = trimmed(text(v, {"commentsCount"}));
        if (!t.empty() && t[0] >= '0' && t[0] <= '9') out.count = t.substr(0, t.find(' '));
        walk(v);
      } else if (k == "messageRenderer" && v.is_object()) {
        out.message = messageText(v);
      } else if (k != "frameworkUpdates" && k != "responseContext") {
        walk(v);
      }
    }
  };
  walk(j);
  return true;
}

std::vector<std::string> tvHeaders(const std::string& accessToken) {
  std::vector<std::string> h = {
      "Content-Type: application/json",
      std::string("X-YouTube-Client-Name: ") + kTvClient.id,
      std::string("X-YouTube-Client-Version: ") + kTvClient.version,
      std::string("User-Agent: ") + kTvClient.userAgent,
      "Origin: https://www.youtube.com",
      "Referer: https://www.youtube.com/tv",
  };
  if (!accessToken.empty()) h.push_back("Authorization: Bearer " + accessToken);
  return h;
}

std::string tvBrowseBody(const std::string& browseId, const std::string& params) {
  json b = {{"context", tvContext()}, {"browseId", browseId}};
  if (!params.empty()) b["params"] = params;
  return b.dump();
}

std::string tvContinuationBody(const std::string& token) {
  return json{{"context", tvContext()}, {"continuation", token}}.dump();
}

std::string accountsListBody() {
  return json{{"context", tvContext()},
              {"accountReadMask",
               {{"returnOwner", true}, {"returnBrandAccounts", true}, {"returnPersonaAccounts", false}}}}
      .dump();
}

bool parseTvFeed(const std::string& body, YtFeed& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  TvWalk w;
  w.out = &out.items;
  for (const char* k : {"contents", "continuationContents", "onResponseReceivedActions"})
    if (const json* c = at(j, {k})) w.walk(*c, k);
  out.more = w.more;
  return true;
}

std::string channelIdInParams(const std::string& params) {
  std::string in = percentDecode(params), bytes;
  int acc = 0, bits = 0;
  for (char c : in) {
    int v = base64Value(c);
    if (v < 0) continue;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes += char((acc >> bits) & 0xFF);
    }
  }
  for (size_t i = 0; i + 24 <= bytes.size(); ++i) {
    if (bytes.compare(i, 2, "UC") != 0) continue;
    bool ok = true;
    for (size_t k = i + 2; k < i + 24 && ok; ++k) {
      char c = bytes[k];
      ok = std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_';
    }
    if (ok) return bytes.substr(i, 24);
  }
  return {};
}

bool parseTvSubscriptions(const std::string& body, YtSubscriptions& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  const json* nav = at(j, {"contents", "tvBrowseRenderer", "content", "tvSecondaryNavRenderer", "sections"});
  if (!nav || !nav->is_array()) return parseTvFeed(body, out.videos);
  TvWalk w;
  w.out = &out.videos.items;
  std::set<std::string> channels;
  for (auto& section : *nav) {
    const json* tabs = at(section, {"tvSecondaryNavSectionRenderer", "tabs"});
    if (!tabs || !tabs->is_array()) continue;
    for (auto& tab : *tabs) {
      const json* tr = at(tab, {"tabRenderer"});
      if (!tr) continue;
      std::string params = str(*tr, {"endpoint", "browseEndpoint", "params"});
      std::string cid = params.empty() ? std::string() : channelIdInParams(params);
      if (cid.empty()) {
        // "All": every channel's newest videos.
        if (const json* c = at(*tr, {"content"})) w.walk(*c, "content");
        continue;
      }
      if (!channels.insert(cid).second) continue;
      Item ch;
      ch.kind = ItemKind::Channel;
      ch.channelId = cid;
      ch.id = youtubeChannelItemId(cid);
      ch.name = text(*tr, {"title"});
      ch.channel = ch.name;
      ch.primary = webImage(largestImage(images(at(*tr, {"thumbnail"}))), ImageKind::Primary);
      ch.primaryAspect = 1;
      if (!ch.name.empty()) out.channels.push_back(std::move(ch));
    }
  }
  out.videos.more = w.more;
  return true;
}

bool parseTvPlaylist(const std::string& body, YtPlaylistPage& out) {
  json j = parse(body);
  if (!j.is_object() || !j.contains("responseContext")) return false;
  out = {};
  Item& pl = out.playlist;
  pl.kind = ItemKind::Playlist;
  pl.primaryAspect = 16.f / 9.f;
  const json* two = nullptr;
  std::function<void(const json&)> find = [&](const json& x) {
    if (two) return;
    if (x.is_object()) {
      if (auto t = x.find("twoColumnRenderer"); t != x.end() && t->is_object()) {
        two = &*t;
        return;
      }
      for (auto& [k, v] : x.items()) find(v);
    } else if (x.is_array()) {
      for (auto& v : x) find(v);
    }
  };
  if (const json* c = at(j, {"contents"})) find(*c);
  if (two) {
    if (const json* m = at(*two, {"leftColumn", "entityMetadataRenderer"})) {
      pl.name = text(*m, {"title"});
      auto lines = tileLines(at(*m, {"bylines"}));
      std::string count, views;
      for (auto& l : lines)
        for (auto& [p, src] : l) {
          if (p.find("video") != std::string::npos) count = p;
          else if (isViews(p)) views = p;
          else if (pl.channel.empty() && !isPublished(p) && p.find("Updated") == std::string::npos) {
            pl.channel = p;
            pl.channelId = channelIdIn(*src);
          }
        }
      joinPart(pl.views, count);
      joinPart(pl.views, views);
    }
    if (const json* list = at(*two, {"rightColumn", "playlistVideoListRenderer"})) {
      std::string id = list->value("playlistId", "");
      if (!id.empty()) pl.id = youtubePlaylistItemId(id);
    }
  } else {
    pl.name = text(j, {"contents", "tvBrowseRenderer", "content", "tvSurfaceContentRenderer", "header",
                       "tvSurfaceHeaderRenderer", "title"});
  }
  TvWalk w;
  w.out = &out.videos;
  for (const char* k : {"contents", "continuationContents"})
    if (const json* c = at(j, {k})) w.walk(*c, k);
  out.more = w.more;
  for (auto& v : out.videos)
    if (!pl.thumb.valid() && v.thumb.valid()) pl.thumb = v.thumb;
  return true;
}

bool parseAccount(const std::string& body, std::string& name, std::string& handle, std::string& photo) {
  json j = parse(body);
  if (!j.is_object()) return false;
  const json* pick = nullptr;
  std::function<void(const json&)> walk = [&](const json& x) {
    if (x.is_object()) {
      if (auto a = x.find("accountItem"); a != x.end() && a->is_object()) {
        if (!pick || flag(&*a, "isSelected")) pick = &*a;
        return;
      }
      for (auto& [k, v] : x.items()) walk(v);
    } else if (x.is_array()) {
      for (auto& v : x) walk(v);
    }
  };
  walk(j);
  if (!pick) return false;
  name = text(*pick, {"accountName"});
  handle = text(*pick, {"channelHandle"});
  photo = largestImage(images(at(*pick, {"accountPhoto"})));
  return !name.empty();
}

double parseClock(const std::string& s) {
  if (s.empty()) return 0;
  double total = 0;
  int parts = 0;
  size_t i = 0;
  while (i < s.size()) {
    size_t j = i;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == i || j - i > 3) return 0;
    total = total * 60 + std::atoi(s.substr(i, j - i).c_str());
    ++parts;
    if (j == s.size()) break;
    if (s[j] != ':') return 0;
    i = j + 1;
  }
  return parts >= 2 && parts <= 3 ? total : 0;
}

std::string viewsText(double n) {
  if (n <= 0) return {};
  char buf[32];
  auto scaled = [&](double v, const char* unit) {
    if (v < 10)
      std::snprintf(buf, sizeof buf, "%.1f%s views", std::floor(v * 10) / 10, unit);
    else
      std::snprintf(buf, sizeof buf, "%.0f%s views", std::floor(v), unit);
    std::string s = buf;
    size_t dot = s.find(".0");
    if (dot != std::string::npos && v < 10) s.erase(dot, 2);
    return s;
  };
  if (n >= 1e9) return scaled(n / 1e9, "B");
  if (n >= 1e6) return scaled(n / 1e6, "M");
  if (n >= 1e3) return scaled(n / 1e3, "K");
  std::snprintf(buf, sizeof buf, "%.0f %s", n, n == 1 ? "view" : "views");
  return buf;
}

std::string dateText(const std::string& d) {
  if (d.size() != 8) return {};
  static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int m = std::atoi(d.substr(4, 2).c_str()), day = std::atoi(d.substr(6, 2).c_str());
  if (m < 1 || m > 12 || day < 1) return {};
  return std::string(months[m - 1]) + " " + std::to_string(day) + ", " + d.substr(0, 4);
}

}  // namespace innertube

namespace {

json itemJson(const Item& it) { return json::parse(serialize(it), nullptr, false); }
json itemsJson(const std::vector<Item>& v) { return json::parse(serialize(v), nullptr, false); }

bool itemFrom(const json& j, const char* key, Item& out) {
  auto it = j.find(key);
  return it != j.end() && deserialize(it->dump(), out);
}

bool itemsFrom(const json& j, const char* key, std::vector<Item>& out) {
  auto it = j.find(key);
  return it != j.end() && deserialize(it->dump(), out);
}

}  // namespace

std::string serialize(const YtFeed& v) { return json{{"items", itemsJson(v.items)}, {"more", v.more}}.dump(); }

static json sortsJson(const std::vector<YtSort>& v) {
  json a = json::array();
  for (auto& s : v) a.push_back({{"label", s.label}, {"token", s.token}, {"selected", s.selected}});
  return a;
}

static std::vector<YtSort> sortsFrom(const json& j) {
  std::vector<YtSort> out;
  if (auto so = j.find("sorts"); so != j.end() && so->is_array())
    for (auto& x : *so) {
      if (!x.is_object()) continue;
      out.push_back({x.value("label", ""), x.value("token", ""), x.value("selected", false)});
    }
  return out;
}

std::string serialize(const YtVideoPage& v) {
  return json{{"video", itemJson(v.video)},
              {"channel", itemJson(v.channel)},
              {"related", itemsJson(v.related)},
              {"more", v.more},
              {"comments",
               {{"token", v.comments.token},
                {"count", v.comments.count},
                {"message", v.comments.message},
                {"sorts", sortsJson(v.comments.sorts)}}}}
      .dump();
}

std::string serialize(const YtComments& v) {
  json items = json::array();
  for (auto& c : v.items)
    items.push_back({{"id", c.id},
                     {"author", c.author},
                     {"authorId", c.authorId},
                     {"avatar", c.avatar.tag},
                     {"avatarFile", c.avatarFile},
                     {"published", c.published},
                     {"text", c.text},
                     {"likes", c.likes},
                     {"replies", c.replies},
                     {"pinned", c.pinned},
                     {"heart", c.heart},
                     {"byCreator", c.byCreator},
                     {"verified", c.verified},
                     {"repliesToken", c.repliesToken}});
  return json{{"items", items},
              {"more", v.more},
              {"sorts", sortsJson(v.sorts)},
              {"count", v.count},
              {"message", v.message},
              {"saved", v.saved}}
      .dump();
}

bool deserialize(const std::string& s, YtComments& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.more = j.value("more", "");
  v.count = j.value("count", "");
  v.message = j.value("message", "");
  v.saved = j.value("saved", false);
  v.sorts = sortsFrom(j);
  auto items = j.find("items");
  if (items == j.end() || !items->is_array()) return false;
  for (auto& x : *items) {
    if (!x.is_object()) continue;
    YtComment c;
    c.id = x.value("id", "");
    c.author = x.value("author", "");
    c.authorId = x.value("authorId", "");
    std::string avatar = x.value("avatar", "");
    if (!avatar.empty()) c.avatar = {"web", ImageKind::Primary, avatar, 0};
    c.avatarFile = x.value("avatarFile", "");
    c.published = x.value("published", "");
    c.text = x.value("text", "");
    c.likes = x.value("likes", "");
    c.replies = x.value("replies", "");
    c.pinned = x.value("pinned", "");
    c.heart = x.value("heart", "");
    c.byCreator = x.value("byCreator", false);
    c.verified = x.value("verified", false);
    c.repliesToken = x.value("repliesToken", "");
    v.items.push_back(std::move(c));
  }
  return true;
}

std::string serialize(const YtChannelPage& v) {
  json sorts = json::array();
  for (auto& s : v.sorts) sorts.push_back({{"label", s.label}, {"token", s.token}, {"selected", s.selected}});
  return json{{"channel", itemJson(v.channel)}, {"videos", itemsJson(v.videos)}, {"more", v.more}, {"sorts", sorts}}
      .dump();
}

bool deserialize(const std::string& s, YtFeed& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.more = j.value("more", "");
  return itemsFrom(j, "items", v.items);
}

bool deserialize(const std::string& s, YtVideoPage& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.more = j.value("more", "");
  if (auto c = j.find("comments"); c != j.end() && c->is_object()) {
    v.comments.token = c->value("token", "");
    v.comments.count = c->value("count", "");
    v.comments.message = c->value("message", "");
    v.comments.sorts = sortsFrom(*c);
  }
  return itemFrom(j, "video", v.video) && itemFrom(j, "channel", v.channel) && itemsFrom(j, "related", v.related);
}

bool deserialize(const std::string& s, YtChannelPage& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.more = j.value("more", "");
  if (auto so = j.find("sorts"); so != j.end() && so->is_array())
    for (auto& x : *so) {
      if (!x.is_object()) continue;
      v.sorts.push_back({x.value("label", ""), x.value("token", ""), x.value("selected", false)});
    }
  return itemFrom(j, "channel", v.channel) && itemsFrom(j, "videos", v.videos);
}

std::string serialize(const YtPlaylistPage& v) {
  return json{{"playlist", itemJson(v.playlist)}, {"videos", itemsJson(v.videos)}, {"more", v.more}}.dump();
}

bool deserialize(const std::string& s, YtPlaylistPage& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.more = j.value("more", "");
  return itemFrom(j, "playlist", v.playlist) && itemsFrom(j, "videos", v.videos);
}

std::string serialize(const YtSubscriptions& v) {
  return json{{"videos", itemsJson(v.videos.items)}, {"more", v.videos.more}, {"channels", itemsJson(v.channels)}}
      .dump();
}

bool deserialize(const std::string& s, YtSubscriptions& v) {
  json j = json::parse(s, nullptr, false);
  if (!j.is_object()) return false;
  v = {};
  v.videos.more = j.value("more", "");
  return itemsFrom(j, "videos", v.videos.items) && itemsFrom(j, "channels", v.channels);
}

}  // namespace mt::media
