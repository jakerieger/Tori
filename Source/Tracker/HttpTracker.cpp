// Copyright 2026 Jake Rieger
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "Tracker/HttpTracker.hpp"

#include "Core/Bencode.hpp"
#include "Core/Encoding.hpp"
#include "Core/Error.hpp"
#include "Net/Http.hpp"

#include <format>
#include <span>

namespace Tori {
    namespace {
        constexpr std::size_t kMaxResponseSize = 2 * 1024 * 1024;

        std::string_view AsChars(const std::span<const std::uint8_t> Bytes) {
            return {reinterpret_cast<const char*>(Bytes.data()), Bytes.size()};
        }

        std::optional<std::string> FailureReason(const std::string_view Body) {
            try {
                std::size_t Consumed      = 0;
                const Bencode::Value Root = Bencode::DecodePrefix(Body, Consumed);
                if (const std::string* Reason = Root.FindString("failure reason")) { return *Reason; }
            } catch (const ParseError&) {}
            return std::nullopt;
        }
    }  // namespace

    std::string_view AnnounceEventName(const AnnounceEvent Event) {
        switch (Event) {
            case AnnounceEvent::Started:
                return "started";
            case AnnounceEvent::Completed:
                return "completed";
            case AnnounceEvent::Stopped:
                return "stopped";
            case AnnounceEvent::None:
                break;
        }
        return {};
    }

    std::string BuildAnnounceUrl(const std::string_view Base, const AnnounceRequest& Request) {
        std::string Url(Base);
        Url += Base.find('?') == std::string_view::npos ? '?' : '&';
        Url += "info_hash=" + PercentEncode(AsChars(Request.Hash.Bytes));
        Url += "&peer_id=" + PercentEncode(AsChars(Request.Id));
        Url += std::format("&port={}&uploaded={}&downloaded={}&left={}&compact=1&numwant={}&key={:08x}",
                           Request.Port,
                           Request.Uploaded,
                           Request.Downloaded,
                           Request.Left,
                           Request.NumWant,
                           Request.Key);
        if (const std::string_view Event = AnnounceEventName(Request.Event); !Event.empty()) {
            Url += "&event=";
            Url += Event;
        }
        if (!Request.TrackerId.empty()) { Url += "&trackerid=" + PercentEncode(Request.TrackerId); }
        return Url;
    }

    AnnounceResponse ParseHttpAnnounceResponse(const std::string_view Body) {
        Bencode::Value Root;
        try {
            // Some trackers append a newline after the dictionary
            std::size_t Consumed = 0;
            Root                 = Bencode::DecodePrefix(Body, Consumed);
        } catch (const ParseError&) { throw TrackerError("tracker sent an invalid response"); }
        if (!Root.IsDict()) { throw TrackerError("tracker sent an invalid response"); }

        if (const std::string* Reason = Root.FindString("failure reason")) {
            throw TrackerError(Reason->empty() ? "tracker refused the announce" : *Reason);
        }

        AnnounceResponse Response;
        if (const auto* Interval = Root.FindInteger("interval")) {
            Response.IntervalSeconds = ClampAnnounceInterval(*Interval);
        }
        if (const auto* MinInterval = Root.FindInteger("min interval")) {
            Response.MinIntervalSeconds = ClampAnnounceInterval(*MinInterval);
        }
        if (const auto* Complete = Root.FindInteger("complete"); Complete && *Complete >= 0) {
            Response.Seeders = static_cast<int>(std::min<Bencode::Integer>(*Complete, INT32_MAX));
        }
        if (const auto* Incomplete = Root.FindInteger("incomplete"); Incomplete && *Incomplete >= 0) {
            Response.Leechers = static_cast<int>(std::min<Bencode::Integer>(*Incomplete, INT32_MAX));
        }
        if (const std::string* Warning = Root.FindString("warning message")) { Response.WarningMessage = *Warning; }
        if (const std::string* TrackerId = Root.FindString("tracker id")) { Response.TrackerId = *TrackerId; }

        if (const std::string* Compact = Root.FindString("peers")) {
            Response.Peers = ParseCompactPeers(*Compact, false);
        } else if (const Bencode::List* Peers = Root.FindList("peers")) {
            // Non-compact form: a list of {ip, port} dictionaries
            for (const Bencode::Value& Peer : *Peers) {
                const std::string* Ip        = Peer.FindString("ip");
                const Bencode::Integer* Port = Peer.FindInteger("port");
                if (!Ip || !Port || *Port <= 0 || *Port > 65535) { continue; }
                if (const auto Address = Endpoint::FromAddress(*Ip, static_cast<std::uint16_t>(*Port))) {
                    Response.Peers.push_back(*Address);
                }
            }
        }
        if (const std::string* Compact6 = Root.FindString("peers6")) {
            const std::vector<Endpoint> V6 = ParseCompactPeers(*Compact6, true);
            Response.Peers.insert(Response.Peers.end(), V6.begin(), V6.end());
        }
        return Response;
    }

    AnnounceResponse HttpAnnounce(const std::string& Url,
                                  const AnnounceRequest& Request,
                                  const std::stop_token Stop,
                                  const std::chrono::milliseconds Timeout) {
        Http::Response Reply;
        try {
            Reply = Http::Get(
              {
                .Url             = BuildAnnounceUrl(Url, Request),
                .UserAgent       = "Tori/0.1",
                .Timeout         = Timeout,
                .MaxResponseSize = kMaxResponseSize,
              },
              Stop);
        } catch (const Http::HttpError& Ex) {
            if (Stop.stop_requested()) { throw TrackerError("cancelled"); }
            if (std::string_view(Ex.what()) == "invalid URL") { throw TrackerError("invalid tracker URL"); }
            if (std::string_view(Ex.what()) == "response is too large") {
                throw TrackerError("tracker response is too large");
            }
            throw TrackerError(Ex.what());
        }

        const std::string& Body = Reply.Body;
        const int Status        = Reply.Status;
        if (Status != 200) {
            // Some trackers pair an error status with a bencoded failure reason
            if (const auto Reason = FailureReason(Body)) { throw TrackerError(*Reason); }
            throw TrackerError(std::format("HTTP {}", Status));
        }
        return ParseHttpAnnounceResponse(Body);
    }
}  // namespace Tori
