import { shadnetTimestamp } from "../clock.js";
import { reply } from "../dispatcher.js";
import { latin1, sizePrefixed, u32le } from "../payload.js";
import { big, decodeProto, encodeProto, encodeProtoWithField, s64, shadnet, u64 } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { isGameBoard } from "../scoreboards.js";
import { CacheError, ScoreError } from "../scores.js";

// cmd_score.cpp. Every request starts with the 12-byte communication id, kept byte for byte.

const GET_SCORE_RESPONSE_HITS = 6;

function readComId(reader) {
    return latin1(reader.fixed(12));
}

function rankData(e) {
    return {
        npId: e.npid,
        pcId: e.pcId,
        rank: e.rank,
        score: u64(e.score),
        hasGameData: e.dataId !== null,
        recordDate: u64(e.timestamp),
        accountId: u64(e.userId),
        sharedRank: e.sharedRank,
    };
}

// GetScoreResponse with the entries of `entries` (a null entry stands for a missing player,
// sent as an all-default row to keep positions).
function scoreResponse(board, entries, withComment, withGameInfo) {
    const resp = {
        rankArray: [],
        commentArray: [],
        infoArray: [],
        lastSortDate: u64(board?.lastSortDate ?? shadnetTimestamp()),
        totalRecord: board ? board.entries.length : 0,
    };
    for (const e of entries) {
        resp.rankArray.push(e ? rankData(e) : {});
        if (withComment) resp.commentArray.push(e ? e.comment : "");
        if (withGameInfo) resp.infoArray.push({ data: e ? e.gameInfo : new Uint8Array(0) });
    }
    return resp;
}

export function getBoardInfos({ hub, reader }) {
    const comId = readComId(reader);
    const boardId = reader.u32();
    if (reader.error) return reply(ErrorType.Malformed);
    const cfg = hub.scores.getBoard(comId, boardId, true);
    if (!cfg) return reply(ErrorType.NotFound);
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.BoardInfo, {
            rankLimit: cfg.rankLimit,
            updateMode: cfg.updateMode,
            sortMode: cfg.sortMode,
            uploadNumLimit: cfg.uploadNumLimit,
            uploadSizeLimit: u64(cfg.uploadSizeLimit),
        }),
    );
}

// The game's own boards show the players' records, whatever number is sent: at the end of a match the
// host sends the totals of everybody in it, and nothing tells whose they are. It sends them before the
// results that change the records; those set the boards by themselves (http/backend/parse.js). At each
// lobby a game sends its own player's, which brings in a record that was changed any other way.
function recordGameScore(hub, session, comId, boardId, cfg, sent) {
    const mine = () => hub.scores.find(hub.scores.ranked(comId, boardId), session.userId, 0);
    let entry = mine();
    if (entry?.score !== sent) {
        const record = hub.backend.player(String(session.userId));
        if (record !== null && hub.scores.followRecord(record, [boardId])) entry = mine();
    }
    return reply(ErrorType.NoError, u32le(entry ? entry.rank : cfg.rankLimit + 1));
}

// Replies with the rank as a raw u32: rank_limit + 1 when the score is not on the board.
export function recordScore({ hub, session, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.RecordScoreRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const cfg = hub.scores.getBoard(comId, req.boardId, true);
    if (!cfg) return reply(ErrorType.DbFail);
    if (isGameBoard(comId, req.boardId)) return recordGameScore(hub, session, comId, req.boardId, cfg, s64(req.score));
    const entry = {
        userId: session.userId,
        pcId: req.pcId,
        score: s64(req.score),
        comment: req.comment,
        gameInfo: req.data,
        timestamp: shadnetTimestamp(),
    };
    const err = hub.scores.recordScore(comId, req.boardId, cfg, entry, big(req.compareDate));
    if (err === ScoreError.NotBest) return reply(ErrorType.ScoreNotBest);
    if (err === ScoreError.DateConflict) return reply(ErrorType.CondFail);
    const e = hub.scores.find(hub.scores.ranked(comId, req.boardId), session.userId, req.pcId);
    return reply(ErrorType.NoError, u32le(e ? e.rank : cfg.rankLimit + 1));
}

// The data follows the request as a u32-size-prefixed blob.
export function recordScoreData({ hub, session, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.RecordScoreGameDataRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const data = reader.blob();
    if (reader.error) return reply(ErrorType.Malformed);
    const cfg = hub.scores.getBoard(comId, req.boardId, false);
    if (!cfg) return reply(ErrorType.NotFound);
    if (data.length > cfg.uploadSizeLimit) return reply(ErrorType.TooLarge);
    const score = s64(req.score);
    switch (hub.scores.checkNoData(comId, req.boardId, session.userId, req.pcId, score)) {
        case CacheError.NotFound:
            return reply(ErrorType.NotFound);
        case CacheError.Invalid:
            return reply(ErrorType.ScoreInvalid);
        case CacheError.HasData:
            return reply(ErrorType.ScoreHasData);
    }
    hub.scores.attachData(comId, req.boardId, session.userId, req.pcId, score, data);
    return reply(ErrorType.NoError);
}

function gameDataReply(data) {
    return data ? reply(ErrorType.NoError, sizePrefixed(data)) : reply(ErrorType.NotFound);
}

export function getScoreData({ hub, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreGameDataRequest, reader);
    if (!req || reader.error || req.npId === "") return reply(ErrorType.Malformed);
    const userId = hub.db.getUserId(req.npId);
    if (userId === null) return reply(ErrorType.NotFound);
    return gameDataReply(hub.scores.gameData(comId, req.boardId, userId, req.pcId));
}

export function getScoreGameDataByAccId({ hub, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreGameDataByAccountIdRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const accountId = s64(req.accountId);
    if (accountId === 0n) return reply(ErrorType.Malformed);
    return gameDataReply(hub.scores.gameData(comId, req.boardId, Number(accountId), req.pcId));
}

export function getScoreRange({ hub, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreRangeRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const board = hub.scores.ranked(comId, req.boardId);
    const start = Math.max(req.startRank, 1) - 1;
    const entries = board ? board.entries.slice(start, start + req.numRanks) : [];
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.GetScoreResponse, scoreResponse(board, entries, req.withComment, req.withGameInfo)),
    );
}

// ScoreCache::GetScoreByIds: one row per requested player, in request order.
function scoresByIds(hub, session, comId, boardId, ids, withComment, withGameInfo) {
    const board = hub.scores.ranked(comId, boardId);
    const entries = ids.map(
        ([userId, pcId]) => hub.scores.find(board, userId, pcId) ?? (userId === session.userId ? hub.scores.hiddenEntry(comId, boardId, userId, pcId) : null),
    );
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.GetScoreResponse, scoreResponse(board, entries, withComment, withGameInfo)),
    );
}

export function getScoreNpid({ hub, session, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreNpIdRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const ids = req.npids.map((e) => [hub.db.getUserId(e.npid) ?? 0, e.pcId]);
    return scoresByIds(hub, session, comId, req.boardId, ids, req.withComment, req.withGameInfo);
}

export function getScoreAccountId({ hub, session, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreAccountIdRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const ids = req.ids.map((e) => [Number(s64(e.accountId)), e.pcId]);
    return scoresByIds(hub, session, comId, req.boardId, ids, req.withComment, req.withGameInfo);
}

// ScoreCache::GetScoreRanked: the caller (if asked) and their friends that have a score with
// character 0, best first, from startRank. `hits` counts them before the paging.
export function getScoreFriends({ hub, session, reader }) {
    const comId = readComId(reader);
    const req = decodeProto(shadnet.GetScoreFriendsRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const board = hub.scores.ranked(comId, req.boardId);
    if (!board) {
        return reply(
            ErrorType.NoError,
            encodeProto(shadnet.GetScoreResponse, scoreResponse(null, [], req.withComment, req.withGameInfo)),
        );
    }
    const userIds = hub.db.getRelationships(session.userId).friends.map((f) => f.userId);
    if (req.includeSelf) userIds.unshift(session.userId);
    const found = [...new Set(userIds.map((id) => hub.scores.find(board, id, 0)).filter(Boolean))];
    found.sort((a, b) => a.rank - b.rank);
    const start = req.startRank === 0 ? 0 : req.startRank - 1;
    const end = req.max > 0 ? Math.min(found.length, start + req.max) : found.length;
    const resp = scoreResponse(board, found.slice(start, Math.max(start, end)), req.withComment, req.withGameInfo);
    return reply(ErrorType.NoError, encodeProtoWithField(shadnet.GetScoreResponse, resp, GET_SCORE_RESPONSE_HITS, found.length));
}
