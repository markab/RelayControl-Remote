#include "door_view.h"
#include <stdio.h>
#include <string.h>

static bool moving(const rc_status_t &s) { return s.state == RC_DOOR_OPENING || s.state == RC_DOOR_CLOSING; }

static const char *state_title(rc_door_state_t s) {
    static const char *const T[] = {"Closed", "Opening", "Open", "Closing", "Stopped"};
    return T[s];
}

bool door_is_moving(const DoorSnapshot &s) {
    return s.link == LINK_OK && s.known && s.ageMs < DOOR_FRESH_MS && s.status.enabled && moving(s.status);
}

DoorView door_view(const DoorSnapshot &s) {
    DoorView v = {"", "", TONE_GREY, -1, false, false, false};
    const char *why = "";
    switch (s.link) {
        case LINK_NOT_SET_UP:
            v.title = "Not set up";
            snprintf(v.detail, sizeof(v.detail), "Hold BOOT for 3 s\nto add this door");
            return v;
        case LINK_NO_WIFI:      v.title = "No Wi-Fi"; why = "Hold BOOT 3 s to set it up"; break;
        case LINK_WAITING:      v.title = "Connecting"; break;
        case LINK_UNREACHABLE:  v.title = "Can't reach"; break;
        case LINK_KEY_REJECTED: v.title = "Not allowed"; why = "Access code not accepted"; v.tone = TONE_PROBLEM; break;
        case LINK_UNSUPPORTED:  v.title = "Can't control"; why = "Controller needs 0.1.3 or later"; v.tone = TONE_PROBLEM; break;
        case LINK_ERROR:        v.title = "Problem"; why = "Unexpected reply"; v.tone = TONE_PROBLEM; break;
        case LINK_OK:
            if (!s.known || s.ageMs >= DOOR_FRESH_MS) {
                v.title = "Connecting";
                break;
            }
            if (!s.status.enabled) {
                v.title = "No door";
                snprintf(v.detail, sizeof(v.detail), "Set up the door relays\non the controller");
                v.tone = TONE_PROBLEM;
                return v;
            }
            v.title = state_title(s.status.state);
            v.position = s.status.position;
            switch (s.status.state) {
                case RC_DOOR_CLOSED:  v.tone = TONE_NORMAL; v.canOpen = true; break;
                case RC_DOOR_OPEN:    v.tone = TONE_NORMAL; v.canClose = true; break;
                case RC_DOOR_STOPPED: v.tone = TONE_NORMAL; v.canOpen = v.canClose = true; break;
                default:              v.tone = TONE_NORMAL; v.canStop = true; break;
            }
            if (s.status.obstruction) {
                v.tone = TONE_PROBLEM;
                snprintf(v.detail, sizeof(v.detail), "Obstruction");
            } else if (moving(s.status) || s.status.state == RC_DOOR_STOPPED) {
                snprintf(v.detail, sizeof(v.detail), "%d%% open", s.status.position);
            }
            return v;
    }
    // No fresh answer: say what was last seen, never as if it were live.
    if (s.known && s.status.enabled) {
        snprintf(v.detail, sizeof(v.detail), "%s%sLast seen: %s", why, *why ? "\n" : "", state_title(s.status.state));
        // Better a Stop that may not get through than none while the door is moving.
        v.canStop = moving(s.status) && s.ageMs < DOOR_STOP_GRACE_MS && s.link != LINK_KEY_REJECTED;
    } else {
        snprintf(v.detail, sizeof(v.detail), "%s", why);
    }
    return v;
}

BothView both_view(const DoorView &a, const DoorView &b) {
    BothView v = {false, false, a.canStop || b.canStop};
    bool ready = a.position >= 0 && b.position >= 0 && !v.canStop;
    v.canOpen = ready && (a.canOpen || b.canOpen);
    v.canClose = ready && (a.canClose || b.canClose);
    return v;
}

const char *door_result_text(rc_result_t r, const char *controllerError) {
    switch (r) {
        case RC_OK:           return nullptr;
        case RC_UNREACHABLE:  return "Not sent: can't reach it";
        case RC_TOO_LATE:     return "Not sent: took too long";
        case RC_NO_REPLY:     return "No reply: check the door";
        case RC_KEY_REJECTED: return "Access code not accepted";
        case RC_UNSUPPORTED:  return "Controller is too old";
        case RC_REFUSED:      return controllerError && *controllerError ? controllerError : "The controller refused";
        default:              return "Unexpected reply";
    }
}

void door_plain_name(const char *in, char *out, size_t size) {
    // U+00C0..U+00FF without their accents; '*' where one letter won't do.
    static const char LATIN[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYTsaaaaaaaceeeeiiiidnooooo*ouuuuyty";
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)in;
    while (*p && n + 1 < size) {
        uint32_t c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        else if (c >= 0x80) c = 0xFFFD;
        while (more-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
        char o = '?';
        if (c >= 0x20 && c < 0x7F) o = (char)c;
        else if (c >= 0xC0 && c <= 0xFF && LATIN[c - 0xC0] != '*') o = LATIN[c - 0xC0];
        else if (c == 0x2018 || c == 0x2019) o = '\'';
        else if (c == 0x201C || c == 0x201D) o = '"';
        else if (c == 0x2013 || c == 0x2014) o = '-';
        else if (c == 0xA0) o = ' ';
        out[n++] = o;
    }
    out[n] = '\0';
}
