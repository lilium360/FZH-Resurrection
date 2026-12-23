import { Dispatcher } from "../dispatcher.js";
import { Command } from "../protocol.js";
import { touchGame } from "../usage.js";
import { create, deleteAccount, getAuthorizationCode, getToken, login, terminate } from "./account.js";
import { addBlock, addFriend, lookupOnlineId, removeBlock, removeFriend, setAppearOffline } from "./friends.js";
import { contextStart, contextStop, createRoom, joinRoom, kickoutRoomMember, leaveRoom, reportJoin } from "./matching.js";
import { sendRoomMessage, setRoomDataExternal, setRoomDataInternal, setRoomMemberDataInternal } from "./matching_data.js";
import {
    getRoomDataExternalList,
    getRoomMemberDataExternalList,
    getUserInfoList,
    getWorldInfoList,
    searchRoom,
    setUserInfo,
} from "./matching_query.js";
import { getServerFeatures, setClientVersion } from "./server.js";
import {
    getBoardInfos,
    getScoreAccountId,
    getScoreData,
    getScoreFriends,
    getScoreGameDataByAccId,
    getScoreNpid,
    getScoreRange,
    recordScore,
    recordScoreData,
} from "./score.js";
import { askHostedRoom, getRelays, requestSignalingInfos, setSignalingAddr } from "./signaling.js";
import { tssGetData } from "./tss.js";
import { syncTrophies, unlockTrophy } from "./trophy.js";
import {
    tusAddAndGetVariable,
    tusDeleteMultiSlotData,
    tusDeleteMultiSlotVariable,
    tusGetData,
    tusGetFriendsDataStatus,
    tusGetFriendsVariable,
    tusGetMultiSlotDataStatus,
    tusGetMultiSlotVariable,
    tusGetMultiUserDataStatus,
    tusGetMultiUserVariable,
    tusSetData,
    tusSetMultiSlotVariable,
    tusTryAndSetVariable,
} from "./tus.js";

// SendToken, SendResetToken, ResetPassword and ResetState are in shadNet's command list but not
// in its dispatcher, so they get Invalid there too.
const withComId = { comId: true };

export const dispatcher = new Dispatcher({ onComIdCommand: touchGame })
    .register(Command.Login, login, { beforeLogin: true })
    .register(Command.Terminate, terminate, { beforeLogin: true })
    .register(Command.Create, create, { beforeLogin: true })
    .register(Command.Delete, deleteAccount)
    .register(Command.AddFriend, addFriend)
    .register(Command.RemoveFriend, removeFriend)
    .register(Command.AddBlock, addBlock)
    .register(Command.RemoveBlock, removeBlock)
    .register(Command.GetServerFeatures, getServerFeatures)
    .register(Command.SetClientVersion, setClientVersion)
    .register(Command.SetAppearOffline, setAppearOffline)
    .register(Command.LookupOnlineId, lookupOnlineId)
    .register(Command.ContextStart, contextStart)
    .register(Command.CreateRoom, createRoom)
    .register(Command.JoinRoom, joinRoom)
    .register(Command.LeaveRoom, leaveRoom)
    .register(Command.SearchRoom, searchRoom)
    .register(Command.RequestSignalingInfos, requestSignalingInfos)
    .register(Command.ContextStop, contextStop)
    .register(Command.SetUserInfo, setUserInfo)
    .register(Command.SetRoomDataInternal, setRoomDataInternal)
    .register(Command.SetRoomDataExternal, setRoomDataExternal)
    .register(Command.KickoutRoomMember, kickoutRoomMember)
    .register(Command.GetWorldInfoList, getWorldInfoList)
    .register(Command.GetRoomDataExternalList, getRoomDataExternalList)
    .register(Command.GetUserInfoList, getUserInfoList)
    .register(Command.GetRoomMemberDataExternalList, getRoomMemberDataExternalList)
    .register(Command.SendRoomMessage, sendRoomMessage)
    .register(Command.SetRoomMemberDataInternal, setRoomMemberDataInternal)
    .register(Command.GetBoardInfos, getBoardInfos, withComId)
    .register(Command.RecordScore, recordScore, withComId)
    .register(Command.RecordScoreData, recordScoreData, withComId)
    .register(Command.GetScoreData, getScoreData, withComId)
    .register(Command.GetScoreRange, getScoreRange, withComId)
    .register(Command.GetScoreFriends, getScoreFriends, withComId)
    .register(Command.GetScoreNpid, getScoreNpid, withComId)
    .register(Command.GetScoreAccountId, getScoreAccountId, withComId)
    .register(Command.GetScoreGameDataByAccId, getScoreGameDataByAccId, withComId)
    .register(Command.GetToken, getToken)
    .register(Command.GetAuthorizationCode, getAuthorizationCode)
    .register(Command.TusSetData, tusSetData, withComId)
    .register(Command.TusGetData, tusGetData, withComId)
    .register(Command.TusSetMultiSlotVariable, tusSetMultiSlotVariable, withComId)
    .register(Command.TusGetMultiSlotVariable, tusGetMultiSlotVariable, withComId)
    .register(Command.TusAddAndGetVariable, tusAddAndGetVariable, withComId)
    .register(Command.TusGetMultiSlotDataStatus, tusGetMultiSlotDataStatus, withComId)
    .register(Command.TusGetMultiUserDataStatus, tusGetMultiUserDataStatus, withComId)
    .register(Command.TusGetFriendsDataStatus, tusGetFriendsDataStatus, withComId)
    .register(Command.TusDeleteMultiSlotData, tusDeleteMultiSlotData, withComId)
    .register(Command.TusGetMultiUserVariable, tusGetMultiUserVariable, withComId)
    .register(Command.TusTryAndSetVariable, tusTryAndSetVariable, withComId)
    .register(Command.TusGetFriendsVariable, tusGetFriendsVariable, withComId)
    .register(Command.TusDeleteMultiSlotVariable, tusDeleteMultiSlotVariable, withComId)
    .register(Command.TssGetData, tssGetData, withComId)
    .register(Command.UnlockTrophy, unlockTrophy, withComId)
    .register(Command.SyncTrophies, syncTrophies, withComId)
    .register(Command.SetSignalingAddr, setSignalingAddr)
    .register(Command.GetRelays, getRelays)
    .register(Command.AskHostedRoom, askHostedRoom)
    .register(Command.ReportJoin, reportJoin);
