#include "ui/FormUiRenderer.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"

#include "ll/api/form/CustomForm.h"
#include "ll/api/form/SimpleForm.h"
#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace gamemod_tacz {

namespace {

constexpr int    kFormRoomsPerPage       = 10;
constexpr int    kFormItemsPerPage       = 12;
constexpr size_t kMaxRenameCodepoints    = 20;

[[nodiscard]] std::string truncateUtf8(std::string_view input, size_t maxCodepoints) {
    size_t bytePos = 0;
    size_t count   = 0;
    while (bytePos < input.size() && count < maxCodepoints) {
        unsigned char const lead = static_cast<unsigned char>(input[bytePos]);
        size_t              step = 1;
        if ((lead & 0x80u) == 0u) {
            step = 1;
        } else if ((lead & 0xE0u) == 0xC0u) {
            step = 2;
        } else if ((lead & 0xF0u) == 0xE0u) {
            step = 3;
        } else if ((lead & 0xF8u) == 0xF0u) {
            step = 4;
        }
        if (bytePos + step > input.size()) {
            break;
        }
        bytePos += step;
        ++count;
    }
    return std::string(input.substr(0, bytePos));
}

[[nodiscard]] std::string trimWhitespace(std::string_view input) {
    size_t start = 0;
    while (start < input.size() && (input[start] == ' ' || input[start] == '\t' || input[start] == '\r'
                                    || input[start] == '\n')) {
        ++start;
    }
    size_t end = input.size();
    while (end > start
           && (input[end - 1] == ' ' || input[end - 1] == '\t' || input[end - 1] == '\r'
               || input[end - 1] == '\n')) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

[[nodiscard]] std::string coloredTeamLabel(TeamId team) {
    switch (team) {
    case TeamId::Red:
        return "§c红队";
    case TeamId::Blue:
        return "§9蓝队";
    case TeamId::Spectator:
        return "§7观战";
    case TeamId::None:
    default:
        return "§7未分配";
    }
}

[[nodiscard]] std::vector<CustomSlotSummaryVm> normalizeFiveCustomSlots(std::vector<CustomSlotSummaryVm> const& src) {
    std::vector<CustomSlotSummaryVm> result;
    result.reserve(5);
    for (int slotIdx = 1; slotIdx <= 5; ++slotIdx) {
        bool found = false;
        for (auto const& entry : src) {
            if (entry.slotIndex == slotIdx) {
                CustomSlotSummaryVm copy = entry;
                if (copy.name.empty()) {
                    copy.name = "自定义方案 " + std::to_string(slotIdx);
                }
                result.push_back(std::move(copy));
                found = true;
                break;
            }
        }
        if (!found) {
            CustomSlotSummaryVm emptySlot;
            emptySlot.slotIndex  = slotIdx;
            emptySlot.name       = "方案 " + std::to_string(slotIdx);
            emptySlot.configured = false;
            result.push_back(std::move(emptySlot));
        }
    }
    return result;
}

[[nodiscard]] std::string
formatAttachmentSummary(std::array<std::string, kAttachmentSlotCount> const& attNames) {
    std::string out;
    int         count = 0;
    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        if (!attNames[i].empty()) {
            if (count > 0) {
                out += " / ";
            }
            out += std::string(toDisplayName(static_cast<AttachmentSlot>(i))) + ":" + attNames[i];
            ++count;
        }
    }
    return count == 0 ? "无" : out;
}

[[nodiscard]] std::string extractString(
    std::unordered_map<std::string, ll::form::CustomFormElementResult> const& values,
    std::string const&                                                        key,
    std::string const&                                                        fallback
) {
    auto const it = values.find(key);
    if (it == values.end()) {
        return fallback;
    }
    if (auto const* str = std::get_if<std::string>(&it->second); str != nullptr) {
        return *str;
    }
    return fallback;
}

[[nodiscard]] int extractInt(
    std::unordered_map<std::string, ll::form::CustomFormElementResult> const& values,
    std::string const&                                                        key,
    int                                                                       fallback
) {
    auto const it = values.find(key);
    if (it == values.end()) {
        return fallback;
    }
    if (auto const* d = std::get_if<double>(&it->second); d != nullptr) {
        return static_cast<int>(std::lround(*d));
    }
    if (auto const* u = std::get_if<::uint64>(&it->second); u != nullptr) {
        return static_cast<int>(*u);
    }
    return fallback;
}

[[nodiscard]] bool extractBool(
    std::unordered_map<std::string, ll::form::CustomFormElementResult> const& values,
    std::string const&                                                        key,
    bool                                                                      fallback
) {
    auto const it = values.find(key);
    if (it == values.end()) {
        return fallback;
    }
    if (auto const* u = std::get_if<::uint64>(&it->second); u != nullptr) {
        return *u != 0;
    }
    if (auto const* d = std::get_if<double>(&it->second); d != nullptr) {
        return *d != 0.0;
    }
    return fallback;
}

} // namespace

struct FormUiRenderer::FormSession {
    explicit FormSession(std::vector<ButtonAction> actions) : buttons(std::move(actions)) {}
    explicit FormSession(ll::form::CustomForm::Callback action) : customAction(std::move(action)) {}

    std::string                    uuid;
    std::vector<ButtonAction>      buttons;
    ll::form::CustomForm::Callback customAction;
};

void FormUiRenderer::setCallbackProvider(CallbackProvider provider) {
    std::lock_guard<std::mutex> lock(mMutex);
    mCallbackProvider = std::move(provider);
}

void FormUiRenderer::setCallbacks(std::shared_ptr<UiActionCallbacks const> callbacks) {
    std::lock_guard<std::mutex> lock(mMutex);
    mDirectCallbacks = std::move(callbacks);
}

void FormUiRenderer::setPreviewHandler(PreviewHandler handler) {
    std::lock_guard<std::mutex> lock(mMutex);
    mPreviewHandler = std::move(handler);
}

std::shared_ptr<UiActionCallbacks const> FormUiRenderer::getCallbacks() const {
    CallbackProvider                         provider;
    std::shared_ptr<UiActionCallbacks const> direct;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        provider = mCallbackProvider;
        direct   = mDirectCallbacks;
    }
    if (provider) {
        return provider();
    }
    return direct;
}

FormUiRenderer::PreviewHandler FormUiRenderer::getPreviewHandler() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mPreviewHandler;
}

void FormUiRenderer::initialize() {
    std::lock_guard lock(mMutex);
    mActive = true;
}

void FormUiRenderer::shutdown() {
    decltype(mSessions) sessions;
    {
        std::lock_guard lock(mMutex);
        mActive = false;
        sessions.swap(mSessions);
        mSettingsOrigins.clear();
    }
    for (auto const& [name, session] : sessions) {
        closeForPlayerName(name, session->uuid);
    }
}

bool FormUiRenderer::beginForm(Player& player, std::shared_ptr<FormSession> const& session) {
    auto const name = player.getRealName();
    if (name.empty() || player.getUuid() == mce::UUID{}) return false;
    session->uuid = player.getUuid().asString();
    std::lock_guard lock(mMutex);
    if (!mActive) return false;
    mSessions[name] = session;
    return true;
}

bool FormUiRenderer::consumeForm(Player& player, FormSession const& expected) {
    if (player.getUuid().asString() != expected.uuid) return false;
    std::lock_guard lock(mMutex);
    auto const it = mSessions.find(player.getRealName());
    if (!mActive || it == mSessions.end() || it->second.get() != &expected) return false;
    mSessions.erase(it);
    return true;
}

void FormUiRenderer::sendSimpleFormWithActions(
    Player& player, ll::form::SimpleForm& form, std::vector<ButtonAction> actions
) {
    auto session = std::make_shared<FormSession>(std::move(actions));
    if (!beginForm(player, session)) return;
    form.sendTo(player, [this, weak = std::weak_ptr{session}](Player& p, int idx, ll::form::FormCancelReason) {
        auto const current = weak.lock();
        if (!current || !consumeForm(p, *current) || idx < 0 || static_cast<size_t>(idx) >= current->buttons.size()) {
            return;
        }
        if (auto const& action = current->buttons[static_cast<size_t>(idx)]; action) {
            try {
                action(p);
            } catch (...) {
            }
        }
    });
}

void FormUiRenderer::sendCustomFormWithAction(Player& player, ll::form::CustomForm& form, FormSession&& action) {
    auto session = std::make_shared<FormSession>(std::move(action));
    if (!beginForm(player, session)) return;
    form.sendTo(
        player,
        [this, weak = std::weak_ptr{session}](
            Player& p, ll::form::CustomFormResult const& result, ll::form::FormCancelReason reason
        ) {
            auto const current = weak.lock();
            if (current && consumeForm(p, *current) && current->customAction) {
                current->customAction(p, result, reason);
            }
        }
    );
}

void FormUiRenderer::closeForPlayer(Player& player) {
    closeForPlayerName(player.getRealName(), player.getUuid().asString());
}

void FormUiRenderer::closeForPlayerName(std::string const& playerName, std::string const& expectedUuid) {
    if (playerName.empty()) return;
    {
        std::lock_guard lock(mMutex);
        if (auto const it = mSessions.find(playerName); it != mSessions.end()
            && (expectedUuid.empty() || it->second->uuid == expectedUuid)) {
            mSessions.erase(it);
        }
    }
    if (!expectedUuid.empty()) {
        auto level = ll::service::getLevel();
        auto* player = level ? level->getPlayer(playerName) : nullptr;
        if (!player || player->getRealName() != playerName || player->getUuid().asString() != expectedUuid) return;
    }
    // Also close non-renderer Game forms (e.g. setup) on explicit close.
    (void)HologramLibFacade::getInstance().closeForm(playerName);
}

bool FormUiRenderer::closeTrackedForm(Player& player) {
    auto const name = player.getRealName();
    {
        std::lock_guard lock(mMutex);
        auto const it = mSessions.find(name);
        if (it == mSessions.end()) return false;
        bool const samePlayer = it->second->uuid == player.getUuid().asString();
        mSessions.erase(it);
        if (!samePlayer) return false;
    }
    return HologramLibFacade::getInstance().closeForm(name);
}

void FormUiRenderer::onPlayerDisconnect(std::string const& playerName, std::string const& uuid) {
    std::lock_guard lock(mMutex);
    if (auto const it = mSessions.find(playerName); it != mSessions.end() && it->second->uuid == uuid) {
        mSessions.erase(it);
    }
    mSettingsOrigins.erase(uuid);
}

// ---------------------------------------------------------------------------
// Screen 1: Room Browser
// ---------------------------------------------------------------------------
void FormUiRenderer::showRoomBrowser(Player& player, RoomBrowserVm const& vm) {
    int const totalRooms = static_cast<int>(vm.rooms.size());
    int const totalPages = std::max(1, (totalRooms + kFormRoomsPerPage - 1) / kFormRoomsPerPage);
    int const safePage   = std::clamp(vm.page, 0, totalPages - 1);

    std::ostringstream content;
    content << "§7当前房间总数: §f" << totalRooms << " §8| §7第 §e" << (safePage + 1) << "/" << totalPages << " §7页\n";
    content << "§7界面偏好: §f" << toDisplayName(vm.uiPref) << " §8(当前: §a" << toDisplayName(vm.effectiveMode)
            << "§8)";
    if (vm.rooms.empty()) {
        content << "\n\n§e暂无可用游戏房间，请联系管理员创建并启用。";
    }

    ll::form::SimpleForm      form("§l§3房间大厅", content.str());
    std::vector<ButtonAction> actions;

    if (!vm.rooms.empty()) {
        int const startIdx = safePage * kFormRoomsPerPage;
        int const endIdx   = std::min(totalRooms, startIdx + kFormRoomsPerPage);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            RoomBrowserEntryVm const& r     = vm.rooms[static_cast<size_t>(idx)];
            std::string const         label = r.displayName.empty() ? r.roomId : r.displayName;
            std::string const         tag   = r.statusTag.empty() ? std::string(toDisplayName(r.state)) : r.statusTag;

            std::string btnText = (r.canJoin ? "§a" : "§c") + std::string("[") + std::string(toModeShortName(r.mode))
                                + "] §f" + label + "\n§7" + tag + " §8| §e" + std::to_string(r.currentPlayers) + "/"
                                + std::to_string(r.maxPlayers);
            form.appendButton(btnText);

            std::string roomId  = r.roomId;
            bool const  canJoin = r.canJoin;
            std::string status  = tag;
            actions.emplace_back([this, roomId = std::move(roomId), canJoin, status = std::move(status)](Player& p) {
                if (!canJoin) {
                    p.sendMessage("§c该房间当前不可加入（" + status + "）。");
                    return;
                }
                if (auto cbs = getCallbacks(); cbs && cbs->onJoinRoom) {
                    cbs->onJoinRoom(p, roomId);
                }
            });
        }
    }

    if (safePage > 0) {
        form.appendButton("§e◀ 上一页");
        actions.emplace_back([this, prevPage = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, prevPage);
            }
        });
    }
    if (safePage + 1 < totalPages) {
        form.appendButton("§e下一页 ▶");
        actions.emplace_back([this, nextPage = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, nextPage);
            }
        });
    }

    form.appendButton("§e刷新房间列表");
    actions.emplace_back([this, safePage](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
            cbs->onOpenRoomBrowser(p, safePage);
        }
    });

    form.appendButton("§b界面风格设置\n§8切换箱子 / 表单模式");
    actions.emplace_back([this](Player& p) {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mSettingsOrigins[p.getUuid().asString()] = SettingsOrigin::RoomBrowser;
        }
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
            cbs->onOpenSettings(p);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 2: Waiting Hub
// ---------------------------------------------------------------------------
void FormUiRenderer::showWaitingHub(Player& player, WaitingHubVm const& vm) {
    std::ostringstream content;
    content << "§7房间: §f" << (vm.roomDisplayName.empty() ? vm.roomId : vm.roomDisplayName) << "\n";
    content << "§7状态: §e" << toDisplayName(vm.state);
    if (vm.timerSec > 0) {
        content << " §8(§6" << vm.timerSec << "秒§8)";
    }
    content << "\n";
    if (isTeamMode(vm.mode)) {
        content << "§7你的队伍: " << coloredTeamLabel(vm.team) << " §8| §c红 " << vm.redCount << "/" << vm.maxPerTeam
                << " §8| §9蓝 " << vm.blueCount << "/" << vm.maxPerTeam << "\n";
    } else {
        content << "§7玩法: §e个人死斗 · 不用选队\n";
    }
    content << "§7准备状态: " << (vm.ready ? "§a已准备" : "§7未准备") << " §8(" << vm.readyCount << "/" << vm.totalCount
            << ")\n";
    content << "§7当前装备: §b" << (vm.activeLoadoutName.empty() ? "默认套装" : vm.activeLoadoutName);

    ll::form::SimpleForm      form("§l§6等待区 · " + (vm.roomDisplayName.empty() ? vm.roomId : vm.roomDisplayName), content.str());
    std::vector<ButtonAction> actions;

    if (isTeamMode(vm.mode)) {
        form.appendButton(
            "§e选择队伍\n§c红 " + std::to_string(vm.redCount) + "/" + std::to_string(vm.maxPerTeam) + " §8| §9蓝 "
            + std::to_string(vm.blueCount) + "/" + std::to_string(vm.maxPerTeam)
        );
        actions.emplace_back([this](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenTeamSelect) cbs->onOpenTeamSelect(p);
        });
    }

    form.appendButton(
        "§b武器配装中心\n§7当前: " + (vm.activeLoadoutName.empty() ? std::string("默认套装") : vm.activeLoadoutName)
    );
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenLoadoutCenter) {
            cbs->onOpenLoadoutCenter(p, false);
        }
    });

    form.appendButton(vm.ready ? "§a✔ 已准备\n§7点击取消准备" : "§e○ 尚未准备\n§a点击立即准备");
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onToggleReady) {
            cbs->onToggleReady(p);
        }
    });

    if (vm.hasPreviewChest && vm.previewChestLoc.has_value() && getPreviewHandler()) {
        BlockLocation const loc          = *vm.previewChestLoc;
        std::string const   previewTitle = vm.previewTitle.empty() ? "当前装备实物预览 (只读)" : vm.previewTitle;
        form.appendButton("§d实物预览当前装备\n§7打开只读模板容器查看真实枪械");
        actions.emplace_back([this, loc, previewTitle](Player& p) {
            if (auto handler = getPreviewHandler()) {
                (void)handler(p, loc, previewTitle);
            }
        });
    }

    form.appendButton(
        "§b界面风格设置\n§7当前偏好: " + std::string(toDisplayName(vm.uiPref))
    );
    actions.emplace_back([this](Player& p) {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mSettingsOrigins[p.getUuid().asString()] = SettingsOrigin::WaitingHub;
        }
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
            cbs->onOpenSettings(p);
        }
    });

    form.appendButton("§c退出当前房间\n§7返回游戏大厅");
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onQuitRoom) {
            cbs->onQuitRoom(p);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 3: Team Select
// ---------------------------------------------------------------------------
void FormUiRenderer::showTeamSelect(Player& player, TeamSelectVm const& vm) {
    std::ostringstream content;
    content << "§7房间: §f" << (vm.roomDisplayName.empty() ? vm.roomId : vm.roomDisplayName) << "\n";
    content << "§7当前队伍: " << coloredTeamLabel(vm.currentTeam) << "\n";
    if (vm.enforceBalance) {
        content << "§8本房间已启用红蓝人数平衡限制。";
    }

    ll::form::SimpleForm      form("§l§e选择队伍", content.str());
    std::vector<ButtonAction> actions;

    form.appendButton(
        "§c§l加入红队" + std::string(vm.currentTeam == TeamId::Red ? " §a[当前]" : "") + "\n§7人数: §c"
        + std::to_string(vm.redCount) + " / " + std::to_string(vm.maxPerTeam)
    );
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectTeam) {
            cbs->onSelectTeam(p, TeamId::Red);
        }
    });

    form.appendButton(
        "§9§l加入蓝队" + std::string(vm.currentTeam == TeamId::Blue ? " §a[当前]" : "") + "\n§7人数: §9"
        + std::to_string(vm.blueCount) + " / " + std::to_string(vm.maxPerTeam)
    );
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectTeam) {
            cbs->onSelectTeam(p, TeamId::Blue);
        }
    });

    form.appendButton("§7返回等待区菜单");
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenWaitingHub) {
            cbs->onOpenWaitingHub(p);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 4: Loadout Center (+ Preset Detail / Clone Target / Slot Action)
// ---------------------------------------------------------------------------
void FormUiRenderer::showLoadoutCenter(Player& player, LoadoutCenterVm const& vm) {
    std::ostringstream content;
    content << "§7当前出战配置: §b" << (vm.activeLoadoutRef.empty() ? "未选择" : vm.activeLoadoutRef) << "\n";
    if (vm.isRespawnSwitch) {
        content << "§e点击任意套装或已配置方案立即切换，下次复活生效。";
    } else {
        content << "§7可直接使用管理员预设套装，也可复制到个人方案 1~5 进行自由改枪。";
    }

    ll::form::SimpleForm form(vm.isRespawnSwitch ? "§l§6复活快速切换装备" : "§l§b武器配装中心", content.str());
    std::vector<ButtonAction> actions;

    // Detail/slot forms share one owned snapshot for their back navigation.
    auto const origin = vm.isRespawnSwitch ? nullptr : std::make_shared<LoadoutCenterVm const>(vm);
    for (auto const& kit : vm.presets) {
        std::string label = (kit.selected ? "§a✔ " : "§e") + std::string("[预设] ") + kit.displayName;
        if (!kit.description.empty()) {
            label += "\n§7" + kit.description;
        }
        form.appendButton(label);

        if (vm.isRespawnSwitch) {
            std::string kitId = kit.id;
            actions.emplace_back([this, kitId = std::move(kitId)](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onSelectPresetKit) {
                    cbs->onSelectPresetKit(p, kitId, true);
                }
            });
        } else {
            actions.emplace_back([this, kit, origin](Player& p) { showPresetKitDetailForm(p, kit, *origin); });
        }
    }

    // Custom slots 1..5
    auto const customSlots = normalizeFiveCustomSlots(vm.customSlots);
    for (auto const& slotVm : customSlots) {
        std::string label = (slotVm.selected ? "§a✔ " : "§b") + std::string("[方案 ")
                          + std::to_string(slotVm.slotIndex) + "] " + slotVm.name;
        if (slotVm.configured) {
            label += "\n§7主:" + (slotVm.primaryName.empty() ? "无" : slotVm.primaryName)
                   + " | 配件:" + std::to_string(slotVm.attachmentCount);
        } else {
            label += "\n§8(尚未配置)";
        }
        form.appendButton(label);

        if (vm.isRespawnSwitch) {
            int const  slotIndex  = slotVm.slotIndex;
            bool const configured = slotVm.configured;
            actions.emplace_back([this, slotIndex, configured](Player& p) {
                if (!configured) {
                    p.sendMessage("§e该自定义方案尚未配置，请在等待区编辑。");
                    return;
                }
                if (auto cbs = getCallbacks(); cbs && cbs->onSelectCustomSlotForMatch) {
                    cbs->onSelectCustomSlotForMatch(p, slotIndex, true);
                }
            });
        } else {
            actions.emplace_back([this, slotVm, origin](Player& p) {
                if (!slotVm.configured) {
                    if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                        cbs->onOpenCustomEditor(p, slotVm.slotIndex);
                    }
                    return;
                }
                showCustomSlotActionForm(p, slotVm, *origin);
            });
        }
    }

    if (!vm.isRespawnSwitch) {
        form.appendButton("§b界面风格设置");
        actions.emplace_back([this](Player& p) {
            {
                std::lock_guard<std::mutex> lock(mMutex);
                mSettingsOrigins[p.getUuid().asString()] = SettingsOrigin::LoadoutCenter;
            }
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
                cbs->onOpenSettings(p);
            }
        });

        form.appendButton("§7返回等待区菜单");
        actions.emplace_back([this](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenWaitingHub) {
                cbs->onOpenWaitingHub(p);
            }
        });
    }

    sendSimpleFormWithActions(player, form, std::move(actions));
}

void FormUiRenderer::showPresetKitDetailForm(
    Player&                player,
    PresetKitVm const&     kit,
    LoadoutCenterVm const& originVm
) {
    std::ostringstream content;
    content << "§e预设套装: §f" << kit.displayName << "\n";
    if (!kit.description.empty()) {
        content << "§7简介: §f" << kit.description << "\n";
    }
    if (kit.isDefault) {
        content << "§e★ 房间默认套装\n";
    }
    content << "§7状态: " << (kit.selected ? "§a当前已选中出战" : "§7未选中");

    ll::form::SimpleForm      form("§l§e预设套装 · " + kit.displayName, content.str());
    std::vector<ButtonAction> actions;

    form.appendButton("§a设为当前出战装备");
    actions.emplace_back([this, kitId = kit.id](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectPresetKit) {
            cbs->onSelectPresetKit(p, kitId, false);
        }
    });

    if (kit.allowCustomizeBase) {
        form.appendButton("§e复制到自定义方案 (二次改造)\n§7克隆到方案 1~5 并自由换枪改配件");
        actions.emplace_back([this, kit, originVm](Player& p) { showCloneTargetSlotForm(p, kit, originVm); });
    }

    if (kit.previewChestLoc.has_value() && getPreviewHandler()) {
        BlockLocation const loc          = *kit.previewChestLoc;
        std::string const   previewTitle = kit.displayName + " (实物预览)";
        form.appendButton("§d实物预览箱 (只读)\n§7查看真实 TaCZ 枪械模型与配件");
        actions.emplace_back([this, loc, previewTitle](Player& p) {
            if (auto handler = getPreviewHandler()) {
                (void)handler(p, loc, previewTitle);
            }
        });
    }

    form.appendButton("§7返回配装中心");
    actions.emplace_back([this, originVm](Player& p) { showLoadoutCenter(p, originVm); });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

void FormUiRenderer::showCloneTargetSlotForm(
    Player&                player,
    PresetKitVm const&     kit,
    LoadoutCenterVm const& originVm
) {
    ll::form::SimpleForm form(
        "§l§e选择克隆目标方案",
        "§7将预设套装 §e" + kit.displayName + " §7复制到哪个个人槽位？\n§c注意：若目标槽位已有配置将被覆盖。"
    );
    std::vector<ButtonAction> actions;

    auto const customSlots = normalizeFiveCustomSlots(originVm.customSlots);
    for (auto const& slotVm : customSlots) {
        std::string label = "§b方案 " + std::to_string(slotVm.slotIndex) + " · " + slotVm.name;
        label += slotVm.configured ? "\n§e⚠ 覆盖现有配置 (主:" + slotVm.primaryName + ")" : "\n§a空槽位 (直接写入)";
        form.appendButton(label);

        std::string kitId     = kit.id;
        int const   slotIndex = slotVm.slotIndex;
        actions.emplace_back([this, kitId = std::move(kitId), slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onClonePresetToCustom) {
                cbs->onClonePresetToCustom(p, kitId, slotIndex);
            }
        });
    }

    form.appendButton("§7返回上一级");
    actions.emplace_back([this, kit, originVm](Player& p) { showPresetKitDetailForm(p, kit, originVm); });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

void FormUiRenderer::showCustomSlotActionForm(
    Player&                    player,
    CustomSlotSummaryVm const& slotVm,
    LoadoutCenterVm const&     originVm
) {
    std::ostringstream content;
    content << "§b自定义方案 " << slotVm.slotIndex << ": §f" << slotVm.name << "\n";
    content << "§7主武器: §f" << (slotVm.primaryName.empty() ? "未装备" : slotVm.primaryName) << "\n";
    content << "§7副武器: §f" << (slotVm.secondaryName.empty() ? "未装备" : slotVm.secondaryName) << "\n";
    content << "§7配件数: §e" << slotVm.attachmentCount << " 件";

    ll::form::SimpleForm      form("§l§b方案 " + std::to_string(slotVm.slotIndex) + " · " + slotVm.name, content.str());
    std::vector<ButtonAction> actions;

    form.appendButton("§a设为当前出战装备");
    actions.emplace_back([this, slotIndex = slotVm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectCustomSlotForMatch) {
            cbs->onSelectCustomSlotForMatch(p, slotIndex, false);
        }
    });

    form.appendButton("§6进入配装工作台编辑\n§7更换武器或白名单配件");
    actions.emplace_back([this, slotIndex = slotVm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
            cbs->onOpenCustomEditor(p, slotIndex);
        }
    });

    form.appendButton("§7返回配装中心");
    actions.emplace_back([this, originVm](Player& p) { showLoadoutCenter(p, originVm); });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 5: Custom Loadout Editor
// ---------------------------------------------------------------------------
void FormUiRenderer::showCustomEditor(Player& player, CustomEditorVm const& vm) {
    std::ostringstream content;
    content << "§b方案 " << vm.slotIndex << ": §f" << (vm.name.empty() ? ("方案 " + std::to_string(vm.slotIndex)) : vm.name)
            << "\n";
    content << "§7来源: §f"
            << (vm.source == LoadoutSourceType::FromPresetClone ? ("预设克隆 (" + vm.baseKitId + ")")
                                                                : "裸枪自由配装")
            << "\n";
    content << "§6主武器: §f" << (vm.primaryId.empty() ? "未选择" : vm.primaryName) << "\n";
    if (!vm.primaryId.empty()) {
        content << "  §8配件: §7" << formatAttachmentSummary(vm.primaryAttNames) << "\n";
    }
    content << "§b副武器: §f" << (vm.secondaryId.empty() ? "未选择" : vm.secondaryName) << "\n";
    if (!vm.secondaryId.empty()) {
        content << "  §8配件: §7" << formatAttachmentSummary(vm.secondaryAttNames) << "\n";
    }
    content << "§a近战: §f" << (vm.meleeName.empty() ? "未选择" : vm.meleeName) << "\n";
    content << "§e战术: §f";
    if (vm.tacticalNames.empty()) {
        content << "未选择";
    } else {
        for (size_t i = 0; i < vm.tacticalNames.size(); ++i) {
            if (i > 0) {
                content << " / ";
            }
            content << vm.tacticalNames[i];
        }
    }

    ll::form::SimpleForm form("§l§6配装工作台 · 方案 " + std::to_string(vm.slotIndex), content.str());
    std::vector<ButtonAction> actions;

    form.appendButton("§a§l保存并设为当前出战方案");
    actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectCustomSlotForMatch) {
            cbs->onSelectCustomSlotForMatch(p, slotIndex, false);
        }
    });

    form.appendButton("§6选择 / 更换主武器\n§7当前: " + (vm.primaryId.empty() ? std::string("未选择") : vm.primaryName));
    actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Primary, true, 0);
        }
    });

    if (!vm.primaryId.empty() && vm.primaryModifiable) {
        form.appendButton("§e主武器 6 槽配件定制\n§7瞄具 / 枪口 / 枪托 / 握把 / 弹匣 / 激光");
        actions.emplace_back([this, vm](Player& p) { showAttachmentSlotMenu(p, vm, true); });
    }

    form.appendButton(
        "§b选择 / 更换副武器\n§7当前: " + (vm.secondaryId.empty() ? std::string("未选择") : vm.secondaryName)
    );
    actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Secondary, false, 0);
        }
    });

    if (!vm.secondaryId.empty() && vm.secondaryModifiable) {
        form.appendButton("§e副武器 6 槽配件定制\n§7瞄具 / 枪口 / 枪托 / 握把 / 弹匣 / 激光");
        actions.emplace_back([this, vm](Player& p) { showAttachmentSlotMenu(p, vm, false); });
    }

    form.appendButton("§a选择近战武器\n§7当前: " + (vm.meleeName.empty() ? std::string("未选择") : vm.meleeName));
    actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Melee, false, 0);
        }
    });

    form.appendButton("§e选择战术装备");
    actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Tactical, false, 0);
        }
    });

    if (vm.allowGunsmithSandbox && vm.primaryModifiable && !vm.primaryId.empty()) {
        form.appendButton("§6进入 3D 原生改枪沙盒 (主武器)\n§7发放临时枪械与白名单配件实时 3D 装配");
        actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onEnterGunsmithSandbox) {
                cbs->onEnterGunsmithSandbox(p, slotIndex, true);
            }
        });
    }

    if (vm.allowGunsmithSandbox && vm.secondaryModifiable && !vm.secondaryId.empty()) {
        form.appendButton("§6进入 3D 原生改枪沙盒 (副武器)\n§7发放临时副武器与白名单配件实时 3D 装配");
        actions.emplace_back([this, slotIndex = vm.slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onEnterGunsmithSandbox) {
                cbs->onEnterGunsmithSandbox(p, slotIndex, false);
            }
        });
    }

    form.appendButton("§b重命名当前方案");
    actions.emplace_back([this, slotIndex = vm.slotIndex, currentName = vm.name](Player& p) {
        showCustomRenameDialog(p, slotIndex, currentName);
    });

    form.appendButton("§e切换编辑其他方案 (1~5)");
    actions.emplace_back([this, vm](Player& p) { showSlotSwitcherForm(p, vm); });

    form.appendButton("§7返回配装中心 (可从预设套装克隆)");
    actions.emplace_back([this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenLoadoutCenter) {
            cbs->onOpenLoadoutCenter(p, false);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

void FormUiRenderer::showAttachmentSlotMenu(Player& player, CustomEditorVm const& vm, bool forPrimary) {
    std::string const& weaponName = forPrimary ? vm.primaryName : vm.secondaryName;
    auto const&        attNames   = forPrimary ? vm.primaryAttNames : vm.secondaryAttNames;

    ll::form::SimpleForm form(
        "§l§e配件槽位 · " + weaponName,
        "§7请选择要安装、更换或卸载的配件槽位："
    );
    std::vector<ButtonAction> actions;

    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        AttachmentSlot const attSlot = static_cast<AttachmentSlot>(i);
        std::string const&   curName = attNames[i];
        form.appendButton(
            "§e" + std::string(toDisplayName(attSlot)) + "\n§7当前: "
            + (curName.empty() ? std::string("§8未安装") : ("§a" + curName))
        );
        actions.emplace_back([this, slotIndex = vm.slotIndex, forPrimary, attSlot](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                cbs->onOpenAttachmentPicker(p, slotIndex, forPrimary, attSlot, 0);
            }
        });
    }

    form.appendButton("§7返回配装工作台");
    actions.emplace_back([this, vm](Player& p) { showCustomEditor(p, vm); });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

void FormUiRenderer::showSlotSwitcherForm(Player& player, CustomEditorVm const& vm) {
    ll::form::SimpleForm      form("§l§b切换编辑方案 (1~5)", "§7选择要打开编辑的自定义方案槽位：");
    std::vector<ButtonAction> actions;

    auto const allSlots = normalizeFiveCustomSlots(vm.allSlots);
    for (auto const& s : allSlots) {
        bool const  active = (s.slotIndex == vm.slotIndex);
        std::string label  = (active ? "§a✔ " : "§b") + std::string("方案 ") + std::to_string(s.slotIndex) + " · "
                          + s.name;
        label += s.configured ? ("\n§7主武器: " + (s.primaryName.empty() ? "无" : s.primaryName)) : "\n§8(空方案)";
        form.appendButton(label);

        actions.emplace_back([this, targetSlot = s.slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                cbs->onOpenCustomEditor(p, targetSlot);
            }
        });
    }

    form.appendButton("§7返回当前工作台");
    actions.emplace_back([this, vm](Player& p) { showCustomEditor(p, vm); });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 6: Armory Picker
// ---------------------------------------------------------------------------
void FormUiRenderer::showArmoryPicker(Player& player, ArmoryPickerVm const& vm) {
    int const totalItems = static_cast<int>(vm.items.size());
    int const totalPages = std::max(1, (totalItems + kFormItemsPerPage - 1) / kFormItemsPerPage);
    int const safePage   = std::clamp(vm.page, 0, totalPages - 1);

    std::string const baseTitle = vm.title.empty() ? ("选择" + std::string(toDisplayName(vm.category))) : vm.title;
    std::ostringstream content;
    content << "§7共 §f" << totalItems << " §7件可选 §8| §7第 §e" << (safePage + 1) << "/" << totalPages << " §7页";
    if (vm.items.empty()) {
        content << "\n\n§e该分类下暂无上架军械，请联系管理员添加。";
    }

    ll::form::SimpleForm      form("§l§b" + baseTitle, content.str());
    std::vector<ButtonAction> actions;

    if (!vm.items.empty()) {
        int const startIdx = safePage * kFormItemsPerPage;
        int const endIdx   = std::min(totalItems, startIdx + kFormItemsPerPage);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            ArmoryPickerItemVm const& item = vm.items[static_cast<size_t>(idx)];
            std::string               btn  = (item.selected ? "§a✔ " : "§f") + item.displayName;
            std::string               sub;
            if (!item.subCategory.empty()) {
                sub += item.subCategory;
            }
            if (item.isBareGun) {
                if (!sub.empty()) {
                    sub += " · ";
                }
                sub += "裸枪";
            }
            if (vm.category == ArmoryCategory::Primary || vm.category == ArmoryCategory::Secondary) {
                if (!sub.empty()) {
                    sub += " · ";
                }
                sub += item.allowModify ? "可改装" : "固定配置";
            }
            if (!sub.empty()) {
                btn += "\n§7" + sub;
            }
            form.appendButton(btn);

            std::string itemId = item.id;
            actions.emplace_back([this,
                                  slotIndex  = vm.loadoutSlotIndex,
                                  category   = vm.category,
                                  forPrimary = vm.forPrimaryWeapon,
                                  itemId     = std::move(itemId)](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onPickArmoryItem) {
                    cbs->onPickArmoryItem(p, slotIndex, category, forPrimary, itemId);
                }
            });
        }
    }

    if (safePage > 0) {
        form.appendButton("§e◀ 上一页");
        actions.emplace_back([this,
                              slotIndex  = vm.loadoutSlotIndex,
                              category   = vm.category,
                              forPrimary = vm.forPrimaryWeapon,
                              prevPage   = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, category, forPrimary, prevPage);
            }
        });
    }
    if (safePage + 1 < totalPages) {
        form.appendButton("§e下一页 ▶");
        actions.emplace_back([this,
                              slotIndex  = vm.loadoutSlotIndex,
                              category   = vm.category,
                              forPrimary = vm.forPrimaryWeapon,
                              nextPage   = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, category, forPrimary, nextPage);
            }
        });
    }

    form.appendButton("§7返回配装工作台");
    actions.emplace_back([this, slotIndex = vm.loadoutSlotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
            cbs->onOpenCustomEditor(p, slotIndex);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 7: Attachment Picker
// ---------------------------------------------------------------------------
void FormUiRenderer::showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) {
    int const totalOptions = static_cast<int>(vm.options.size());
    int const totalPages   = std::max(1, (totalOptions + kFormItemsPerPage - 1) / kFormItemsPerPage);
    int const safePage     = std::clamp(vm.page, 0, totalPages - 1);

    std::ostringstream content;
    content << "§7武器: §f" << vm.weaponDisplayName << "\n";
    content << "§7槽位: §e" << toDisplayName(vm.slot) << " §8| §7第 §e" << (safePage + 1) << "/" << totalPages
            << " §7页";
    if (vm.options.empty()) {
        content << "\n\n§e暂无适用于此槽位的白名单配件。";
    }

    ll::form::SimpleForm      form("§l§e配件选择 · " + std::string(toDisplayName(vm.slot)), content.str());
    std::vector<ButtonAction> actions;

    // Uninstall button at top for fast removal
    form.appendButton("§c✖ 卸载当前配件\n§7恢复此槽位为原厂留空状态");
    actions.emplace_back([this, slotIndex = vm.loadoutSlotIndex, forPrimary = vm.forPrimaryWeapon, attSlot = vm.slot](
                             Player& p
                         ) {
        if (auto cbs = getCallbacks(); cbs && cbs->onPickAttachment) {
            cbs->onPickAttachment(p, slotIndex, forPrimary, attSlot, "");
        }
    });

    if (!vm.options.empty()) {
        int const startIdx = safePage * kFormItemsPerPage;
        int const endIdx   = std::min(totalOptions, startIdx + kFormItemsPerPage);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            ArmoryPickerItemVm const& opt = vm.options[static_cast<size_t>(idx)];
            bool const                isSelected =
                opt.selected || (!vm.currentAttachmentId.empty() && opt.id == vm.currentAttachmentId);
            std::string btn = (isSelected ? "§a✔ " : "§f") + opt.displayName;
            if (!opt.subCategory.empty()) {
                btn += "\n§7" + opt.subCategory;
            }
            form.appendButton(btn);

            std::string attId = opt.id;
            actions.emplace_back([this,
                                  slotIndex  = vm.loadoutSlotIndex,
                                  forPrimary = vm.forPrimaryWeapon,
                                  attSlot    = vm.slot,
                                  attId      = std::move(attId)](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onPickAttachment) {
                    cbs->onPickAttachment(p, slotIndex, forPrimary, attSlot, attId);
                }
            });
        }
    }

    if (safePage > 0) {
        form.appendButton("§e◀ 上一页");
        actions.emplace_back([this,
                              slotIndex  = vm.loadoutSlotIndex,
                              forPrimary = vm.forPrimaryWeapon,
                              attSlot    = vm.slot,
                              prevPage   = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                cbs->onOpenAttachmentPicker(p, slotIndex, forPrimary, attSlot, prevPage);
            }
        });
    }
    if (safePage + 1 < totalPages) {
        form.appendButton("§e下一页 ▶");
        actions.emplace_back([this,
                              slotIndex  = vm.loadoutSlotIndex,
                              forPrimary = vm.forPrimaryWeapon,
                              attSlot    = vm.slot,
                              nextPage   = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                cbs->onOpenAttachmentPicker(p, slotIndex, forPrimary, attSlot, nextPage);
            }
        });
    }

    form.appendButton("§7返回配装工作台");
    actions.emplace_back([this, slotIndex = vm.loadoutSlotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
            cbs->onOpenCustomEditor(p, slotIndex);
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 8: Player UI Settings
// ---------------------------------------------------------------------------
void FormUiRenderer::showSettingsMenu(Player& player, PlayerSettingsVm const& vm) {
    bool const allowSwitch = ConfigManager::getInstance().get().ui.allowPlayerSwitchStyle;

    std::ostringstream content;
    content << "§7检测平台: §f" << (vm.platformName.empty() ? "Unknown" : vm.platformName) << "\n";
    content << "§7终端分类: §b" << toDisplayName(vm.detectedCategory) << "\n";
    content << "§7当前偏好: §e" << toDisplayName(vm.currentPref) << "\n";
    content << "§7当前生效: §a" << toDisplayName(vm.effectiveMode);
    if (!allowSwitch) {
        content << "\n\n§c服务器当前已禁止手动切换界面风格。";
    }

    ll::form::SimpleForm      form("§l§b界面风格设置", content.str());
    std::vector<ButtonAction> actions;

    auto addPrefBtn = [&](UiStylePreference pref, std::string title, std::string sub) {
        if (vm.currentPref == pref) {
            title = "§a✔ " + title + " [当前]";
        }
        form.appendButton(title + "\n§7" + sub);
        actions.emplace_back([this, pref, allowSwitch](Player& p) {
            if (!allowSwitch) {
                p.sendMessage("§c服务器已禁止手动切换界面风格。");
                return;
            }
            if (auto cbs = getCallbacks(); cbs && cbs->onChangeUiPreference) {
                cbs->onChangeUiPreference(p, pref);
            }
        });
    };

    addPrefBtn(UiStylePreference::Auto, "§a自动模式 (Auto)", "PC 默认箱子菜单，移动/手柄默认原生表单");
    addPrefBtn(UiStylePreference::Chest, "§e箱子菜单模式 (Chest)", "使用虚拟容器箱子界面，支持不闪烁切页");
    addPrefBtn(UiStylePreference::Form, "§b原生表单模式 (Form)", "使用基岩版原生按钮表单，适合触屏与手柄");

    SettingsOrigin origin = SettingsOrigin::None;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mSettingsOrigins.find(player.getUuid().asString()); it != mSettingsOrigins.end()) {
            origin = it->second;
        }
    }

    form.appendButton("§7返回上一级");
    actions.emplace_back([this, origin](Player& p) {
        auto cbs = getCallbacks();
        switch (origin) {
        case SettingsOrigin::RoomBrowser:
            if (cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, 0);
            }
            break;
        case SettingsOrigin::WaitingHub:
            if (cbs && cbs->onOpenWaitingHub) {
                cbs->onOpenWaitingHub(p);
            }
            break;
        case SettingsOrigin::LoadoutCenter:
            if (cbs && cbs->onOpenLoadoutCenter) {
                cbs->onOpenLoadoutCenter(p, false);
            }
            break;
        case SettingsOrigin::None:
        default:
            break;
        }
    });

    sendSimpleFormWithActions(player, form, std::move(actions));
}

// ---------------------------------------------------------------------------
// Always-CustomForm Dialogs: Custom Slot Rename & Admin Room Params Edit
// ---------------------------------------------------------------------------
void FormUiRenderer::showCustomRenameDialog(Player& player, int slotIndex, std::string const& currentName) {
    ll::form::CustomForm form("§l§b重命名方案 #" + std::to_string(slotIndex));
    form.appendLabel("§7请输入新的方案显示名称（1~20 个字符），提交后自动保存。");
    form.appendInput("name", "方案名称", "例如：近战突击 / 远程狙击", currentName);

    sendCustomFormWithAction(
        player,
        form,
        FormSession{[this, slotIndex](Player& p, ll::form::CustomFormResult const& res, ll::form::FormCancelReason reason) {
            if (!res) {
                if (reason != ModalFormCancelReason::UserClosed) return;
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                    cbs->onOpenCustomEditor(p, slotIndex);
                }
                return;
            }
            std::string trimmed = trimWhitespace(extractString(*res, "name", ""));
            if (trimmed.empty()) {
                p.sendMessage("§c方案名称不能为空，已取消重命名。");
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                    cbs->onOpenCustomEditor(p, slotIndex);
                }
                return;
            }
            trimmed = truncateUtf8(trimmed, kMaxRenameCodepoints);
            if (trimmed.empty()) {
                p.sendMessage("§c方案名称无效，已取消重命名。");
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                    cbs->onOpenCustomEditor(p, slotIndex);
                }
                return;
            }
            if (auto cbs = getCallbacks(); cbs && cbs->onRenameCustomSlot) {
                cbs->onRenameCustomSlot(p, slotIndex, trimmed);
            }
        }}
    );
}

void FormUiRenderer::showRoomParamsForm(Player& player, RoomParamsEditVm const& vm) {
    ll::form::CustomForm form("§l§6房间参数配置 · " + vm.roomId);
    form.appendLabel("§7房间 ID: §f" + vm.roomId + " §8（修改后立即保存至房间配置文件）");
    form.appendInput("displayName", "房间显示名称", "输入显示名称", vm.displayName);
    form.appendSlider("maxPlayers", "最大玩家人数", 2.0, 64.0, 1.0, static_cast<double>(std::clamp(vm.maxPlayers, 2, 64)));
    form.appendSlider(
        "minPlayers",
        "最小开局人数",
        1.0,
        32.0,
        1.0,
        static_cast<double>(std::clamp(vm.minPlayers, 1, 32))
    );
    form.appendSlider(
        "countdownSec",
        "开局倒计时 (秒)",
        3.0,
        60.0,
        1.0,
        static_cast<double>(std::clamp(vm.countdownSec, 3, 60))
    );
    form.appendSlider(
        "waitTimeoutSec",
        "等待超时 (秒)",
        30.0,
        600.0,
        10.0,
        static_cast<double>(std::clamp(vm.waitTimeoutSec, 30, 600))
    );
    form.appendSlider(
        "targetScore",
        "胜利目标分",
        5.0,
        300.0,
        5.0,
        static_cast<double>(std::clamp(vm.targetScore, 5, 300))
    );
    form.appendSlider(
        "matchDurationSec",
        "单局时长 (秒)",
        60.0,
        1800.0,
        30.0,
        static_cast<double>(std::clamp(vm.matchDurationSec, 60, 1800))
    );
    form.appendSlider(
        "respawnDelaySec",
        "复活延迟 (秒)",
        0.0,
        15.0,
        1.0,
        static_cast<double>(std::clamp(vm.respawnDelaySec, 0, 15))
    );
    form.appendToggle("friendlyFire", "允许队友伤害 (Friendly Fire)", vm.friendlyFire);
    form.appendToggle("allowJoinInProgress", "允许中途加入 (JIP)", vm.allowJoinInProgress);
    form.appendToggle("enforceTeamBalance", "强制红蓝队伍人数平衡", vm.enforceTeamBalance);

    sendCustomFormWithAction(
        player,
        form,
        FormSession{[this, original = vm](Player& p, ll::form::CustomFormResult const& res, ll::form::FormCancelReason) {
            if (!res) return;
            RoomParamsEditVm updated = original;
            std::string      name    = trimWhitespace(extractString(*res, "displayName", original.displayName));
            if (!name.empty()) {
                updated.displayName = std::move(name);
            }
            updated.maxPlayers = std::clamp(extractInt(*res, "maxPlayers", original.maxPlayers), 2, 64);
            updated.minPlayers = std::clamp(extractInt(*res, "minPlayers", original.minPlayers), 1, updated.maxPlayers);
            updated.countdownSec = std::clamp(extractInt(*res, "countdownSec", original.countdownSec), 3, 60);
            updated.waitTimeoutSec = std::clamp(extractInt(*res, "waitTimeoutSec", original.waitTimeoutSec), 30, 600);
            updated.targetScore = std::clamp(extractInt(*res, "targetScore", original.targetScore), 5, 300);
            updated.matchDurationSec =
                std::clamp(extractInt(*res, "matchDurationSec", original.matchDurationSec), 60, 1800);
            updated.respawnDelaySec = std::clamp(extractInt(*res, "respawnDelaySec", original.respawnDelaySec), 0, 15);
            updated.friendlyFire = extractBool(*res, "friendlyFire", original.friendlyFire);
            updated.allowJoinInProgress = extractBool(*res, "allowJoinInProgress", original.allowJoinInProgress);
            updated.enforceTeamBalance = extractBool(*res, "enforceTeamBalance", original.enforceTeamBalance);

            if (auto cbs = getCallbacks(); cbs && cbs->onSubmitRoomParamsEdit) {
                cbs->onSubmitRoomParamsEdit(p, updated);
            }
        }}
    );
}

} // namespace gamemod_tacz
