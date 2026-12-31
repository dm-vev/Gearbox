/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeCommsState.hpp
 *
 * Shared internal PSRAM-placed comms binding struct used by
 * `TDeckShellBridgeComms.cpp` and `TDeckShellBridgeCommsSync.cpp`.
 */

#pragma once

#include <array>
#include <cstdint>

#include "TDeckBridgeSyncPump.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckRadioAudioPump.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"

namespace gbx::system_image
{

struct ShellBridgeCommsState
{
    TDeckStorageClock& storageClock;
    TDeckLiveServices& services;
    TDeckBridgeSyncPump& bridgeSync;

    apps::telegram_communicator::ITelegramLivePort* telegramPortPtr{nullptr};
    apps::mail_client::IMailLivePort* mailPortPtr{nullptr};
    apps::mesh_communicator::IMeshLivePort* meshPortPtr{nullptr};
    apps::rss_reader::IRssLivePort* rssPortPtr{nullptr};
    apps::ai_assistant::IAiLivePort* aiPortPtr{nullptr};

    apps::telegram_communicator::TelegramChatController telegramCtrl{};
    apps::mail_client::MailInboxModel mailModel{};
    apps::mesh_communicator::MeshChatController meshCtrl{};
    apps::rss_reader::RssFeedStore rssStore{};
    apps::ai_assistant::AiSessionModel aiModel{};

    apps::telegram_communicator::TelegramLiveBinding telegram;
    apps::mail_client::MailLiveBinding mail;
    apps::mesh_communicator::MeshLiveBinding mesh;
    apps::rss_reader::RssLiveBinding rss;
    apps::ai_assistant::AiLiveBinding ai;

    std::uint32_t commsVersion{0U};
    apps::desktop_shell::LiveTelegramAuthStatus tgAuth{};
    std::array<std::uint8_t, 11264U> scratchEnv{};
    std::array<std::uint8_t, 11264U> scratchWork{};

    ShellBridgeCommsState(ShellBridgeDeps& d,
                          apps::telegram_communicator::ITelegramLivePort& tgPort,
                          apps::mail_client::IMailLivePort& mPort,
                          apps::mesh_communicator::IMeshLivePort& lPort,
                          apps::rss_reader::IRssLivePort& rPort,
                          apps::ai_assistant::IAiLivePort& aPort) noexcept
        : storageClock(d.storageClock)
        , services(d.services)
        , bridgeSync(d.bridgeSync)
        , telegramPortPtr(&tgPort)
        , mailPortPtr(&mPort)
        , meshPortPtr(&lPort)
        , rssPortPtr(&rPort)
        , aiPortPtr(&aPort)
        , telegram(telegramCtrl, tgPort)
        , mail(mailModel, mPort)
        , mesh(meshCtrl, lPort)
        , rss(rssStore, rPort)
        , ai(aiModel, aPort)
    {
    }
};

} // namespace gbx::system_image
