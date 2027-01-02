// Gearbox6 OS — live communications checks for the desktop interaction fixture.
#pragma once

void Choose(unsigned steps) noexcept
{
    Key(K::Menu);
    for (unsigned i = 0; i < steps; ++i)
        Key(K::Down);
    Key(K::Enter);
}

bool HasText(std::string_view text) noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    for (std::size_t i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& node = tree.Node(static_cast<NodeId>(i));
        if (tree.TextOf(node.text0) == text)
            return true;
    }
    return false;
}

void LiveMessages() noexcept
{
    using namespace gbx::apps;
    gbx::test::stage4::AllServicePorts port{};
    mail_client::MailInboxModel mail{};
    mail_client::MailLiveBinding inbox{mail, port};
    telegram_communicator::TelegramChatController tg{};
    telegram_communicator::TelegramLiveBinding telegram{tg, port};
    DesktopShellLiveContext live{};
    live.mail = &inbox;
    live.telegram = &telegram;
    sh.BindLiveContext(&live);
    mail_client::MailMessage message{};
    message.folder = mail_client::MailFolder::Inbox;
    Check(message.snippet.assign("First\nSecond\nThird\nFourth\nFifth\nLast") &&
              mail.AddMessage(message).is_ok(),
          "Prepare multi-line live mail");
    Open(A::MailClient);
    sh.HandleInput({K::Enter, 0, true}, ++now);
    Key(K::Down);
    Key(K::Down);
    const auto* bar = Node(UiNodeKind::Scrollbar);
    Check(bar && bar->i0 == 5 && bar->i1 == 6 && bar->i2 == 1 && HasText("Last") &&
              !HasText("First") && mail.FindMessage(1) && mail.FindMessage(1)->IsRead(),
          "Live mail marks read and stops at the last full page");
    Key(K::Back);
    Check(inbox.SetDraft("user@example.invalid", "Draft", "Text").is_ok(), "Prepare live draft");
    Open(A::MailClient);
    Tap(64, 33);
    Tap(98, 169);
    Check(HasText("Drafts") && HasText("user@example.invalid"), "Fifth folder contains live draft");
    Key(K::Enter);
    Tap(24, 230);
    Check(mail.GetDraft().active && !mail.OutboxCount() && !Node(UiNodeKind::TextInput),
          "Save draft softkey does not send");
    Key(K::Enter);
    Key(K::Enter);
    Check(mail.OutboxCount() == 1 && HasText("Outbox"), "Enter queues once in live outbox");

    using Dialog = telegram_communicator::DialogKind;
    Check(tg.AddDialog(1, 0, Dialog::Group, "One").is_ok() &&
              tg.AddDialog(2, 0, Dialog::Group, "Two").is_ok() &&
              tg.IngestIncoming(1, "Peer", "match one") &&
              tg.IngestIncoming(2, "Peer", "match two"),
          "Prepare two dialogs");
    Open(A::TelegramCommunicator);
    Choose(3);
    Check(tg.ActiveDialogId() == 2, "Next chat opens the second dialog");
    Choose(2);
    Key(K::Char, 'm');
    Key(K::Enter);
    Check(tg.ActiveDialogId() == 2, "Scoped search targets the selected chat");
    Key(K::Back);
    Check(Node(UiNodeKind::SearchBar), "Back restores search");
    Key(K::Back);
    Check(sh.ActiveCursor() == 1 && !Node(UiNodeKind::SearchBar), "Back restores dialog cursor");
    Choose(4);
    Check(tg.FindDialog(2) && tg.FindDialog(2)->muted, "Mute targets restored dialog");
    sh.BindLiveContext(nullptr);
}

void LiveTabs() noexcept
{
    using namespace gbx::apps;
    gbx::test::stage4::AllServicePorts port{};
    mesh_communicator::MeshChatController mesh{};
    mesh_communicator::MeshLiveBinding radio{mesh, port};
    rss_reader::RssFeedStore store{};
    rss_reader::RssLiveBinding rss{store, port};
    ai_assistant::AiSessionModel model{};
    ai_assistant::AiLiveBinding ai{model, port};
    DesktopShellLiveContext live{};
    live.mesh = &radio;
    live.rss = &rss;
    live.ai = &ai;
    sh.BindLiveContext(&live);
    const auto protocol = mesh.ActiveProtocol();
    Check(mesh.UpsertThread(8, protocol, "First").is_ok() &&
              mesh.UpsertThread(9, protocol, "Second").is_ok(),
          "Prepare mesh peers");
    Open(A::MeshCommunicator);
    Tap(280, 35);
    Check(sh.ActiveSubTab() == 2 && mesh.ActiveProtocol() == protocol, "Tap Radio keeps protocol");
    Tap(155, 35);
    Check(sh.ActiveSubTab() == 1 && mesh.ActiveProtocol() == protocol, "Tap Nodes keeps protocol");
    Tap(45, 35);
    if (const auto* row = Node(UiNodeKind::ChatMessage, 1))
        Tap(row->x + 10, row->y + 10);
    Check(sh.ActiveSubTab() == 0 && mesh.SelectedThreadIndex() == 1, "Tap selects live row index");

    constexpr std::string_view url = "https://example.invalid/item";
    const auto id = store.SubscribeFeed("Test", "https://example.invalid/feed");
    std::array<char, 240> summary{};
    summary.fill('W');
    Check(id && store.PushArticle(*id, "News", {summary.data(), summary.size()}, 1, url),
          "Prepare cached article");
    Open(A::RssReader);
    sh.HandleInput({K::Enter, 0, true}, ++now);
    Key(K::Down);
    const auto* bar = Node(UiNodeKind::Scrollbar);
    Check(bar && bar->i0 == 7 && bar->i2 == 1 && HasText("Offline - cached items") &&
              HasText("1.1.1970"),
          "Live RSS scrolls before repaint and shows the cached date");
    Choose(2);
    Key(K::Down);
    Check(sh.ActiveDetailOpen() && HasText(url), "Short RSS link stays visible after scrolling");

    Open(A::AiAssistant);
    Check(model.BeginAssistantStream(1) && model.AppendStreamChunk("Synthetic reply", 4).is_ok() &&
              model.FinishAssistantStream().is_ok(),
          "Prepare completed assistant reply");
    Choose(4);
    Check(HasText("Synthetic reply") && Node(UiNodeKind::TextInput),
          "Live option reuses a completed reply in the chat");
    sh.BindLiveContext(nullptr);
    Home();
}
