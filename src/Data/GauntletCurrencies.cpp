#include "GauntletCurrencies.hpp"
#include "CustomGauntletManager.hpp"
#include <Geode/Geode.hpp>
#include <arcticwoof.currency-reward-api/API.hpp>

using namespace geode::prelude;

namespace {

constexpr auto CrystalSprite = "GR_crystal_001.png"_spr;
constexpr auto CoinSprite = "GR_gauntletCoin_001.png"_spr;

constexpr auto LevelCrystalsID = "level-crystals"_spr;
constexpr auto ChestCoinsID = "chest-coins"_spr;
constexpr auto ChestCrystalsID = "chest-crystals"_spr;

arcticwoof::CurrencyQueue* queue(char const* spriteFile, std::string_view id, int previousTotal, int count) {
    auto currency = arcticwoof::CurrencyQueue::createWithSprite(CCSprite::create(spriteFile), id, true);
    if (!currency) {
        log::warn("Currency Reward API unavailable, '{}' not shown", id);
        return nullptr;
    }
    currency->setValue(previousTotal);
    currency->setCount(count);
    currency->setShine(false);
    return currency;
}

void removeQueued(std::string_view id) {
    if (auto currency = arcticwoof::CurrencyQueue::getID(id)) currency->removeFromQueue();
}

}

namespace gauntlet_currency {

void queueLevelCrystals(int previousTotal, int reward) {
    if (reward <= 0) return;
    if (auto crystals = queue(CrystalSprite, LevelCrystalsID, previousTotal, reward)) {
        crystals->setPulseColor({255, 255, 128}, {255, 255, 255}, 0.5f);
    }
}

void queueChestReward(int rewardCoins) {
    if (rewardCoins <= 0) return;
    auto* manager = CustomGauntletManager::get();

    int coinTotal = manager->getCoinTotal();
    if (auto coins = queue(CoinSprite, ChestCoinsID, std::max(0, coinTotal - rewardCoins), rewardCoins)) {
        coins->setPulseColor({255, 215, 134}, {255, 255, 255}, 0.35f);
    }

    // visual only: completing a gauntlet awards no crystals, the counter just lands on the current total
    int crystalTotal = manager->getCrystalTotal();
    if (auto crystals = queue(CrystalSprite, ChestCrystalsID, std::max(0, crystalTotal - rewardCoins), rewardCoins)) {
        crystals->setPulseColor({251, 255, 143}, {255, 255, 255}, 0.35f);
    }
}

bool chestRewardPending() {
    return arcticwoof::CurrencyQueue::getID(ChestCoinsID) != nullptr;
}

void clearChestReward() {
    removeQueued(ChestCoinsID);
    removeQueued(ChestCrystalsID);
}

void showPendingChestReward(CCPoint position) {
    if (!chestRewardPending()) return;
    if (!arcticwoof::CurrencyQueue::createEmptyLayer(position)) {
        log::warn("Could not create the chest reward layer");
        clearChestReward();
    }
}

}
