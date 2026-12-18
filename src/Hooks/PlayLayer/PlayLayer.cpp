#include "PlayLayer.hpp"
#include "../../Data/CustomGauntletManager.hpp"
#include "../../Data/GauntletCurrencies.hpp"
#include "../../Managers/StatsSyncManager.hpp"

using namespace geode::prelude;

namespace {

// returns the crystals granted for this completion, 0 if none
int claimCrystalReward(PlayLayer* playLayer) {
    if (playLayer->m_isPracticeMode || !playLayer->m_level) return 0;

    int levelID = playLayer->m_level->m_levelID.value();

    // eligibility comes from saved progress (same rule as the island locks), not from how the level was opened,
    // so replays after exiting, vault entries etc. all count
    auto* manager = CustomGauntletManager::get();
    if (!manager->isCustomGauntletLevel(levelID)) return 0;
    if (manager->isLevelRewardClaimed(levelID)) return 0;
    if (!manager->isLevelUnlocked(levelID)) return 0;

    int reward = CustomGauntletManager::crystalsForLevel(playLayer->m_level);
    int previousTotal = manager->getCrystalTotal();
    manager->markLevelRewardClaimed(levelID);
    manager->addCrystals(reward);

    // flush now so a crash before the game's normal save doesn't lose the claim
    if (auto res = Mod::get()->saveData(); res.isErr()) {
        log::warn("Failed to save claimed level reward: {}", res.unwrapErr());
    }

    // shown by the Currency Reward API on the EndLevelLayer
    gauntlet_currency::queueLevelCrystals(previousTotal, reward);
    return reward;
}

}

void GRPlayLayer::levelComplete() {
    // queue before the original runs, so the currency is waiting when the EndLevelLayer is shown
    int reward = claimCrystalReward(this);

    PlayLayer::levelComplete();

    if (reward <= 0) return;

    int levelID = m_level->m_levelID.value();
    auto* manager = CustomGauntletManager::get();

    StatsSyncManager::get()->sync(manager->getCrystalTotal(), manager->getCoinTotal());

    manager->markLevelSyncPending(levelID);
    StatsSyncManager::get()->completeLevel(levelID, [manager, levelID](bool success, std::string const& error) {
        if (!success) {
            log::warn("Level completion sync failed, will retry later: {}", error);
            return;
        }
        manager->clearLevelSyncPending(levelID);

        auto* gauntlet = manager->findGauntletForLevel(levelID);
        if (!gauntlet || !manager->isGauntletFullyCompleted(*gauntlet)) return;
        if (manager->isGauntletRewardSynced(gauntlet->id)) return;

        int gauntletId = gauntlet->id;
        manager->markGauntletSyncPending(gauntletId);
        StatsSyncManager::get()->completeGauntlet(
            gauntletId,
            [gauntletId](bool success, int rewardCoins, std::string const& error) {
                if (!success) {
                    log::warn("Gauntlet completion sync failed, will retry later: {}", error);
                    return;
                }
                auto* manager = CustomGauntletManager::get();
                manager->clearGauntletSyncPending(gauntletId);
                manager->markGauntletRewardSynced(gauntletId);
                manager->addCoins(rewardCoins);
                manager->markPendingGauntletReward(gauntletId, rewardCoins);
            }
        );
    });
}
