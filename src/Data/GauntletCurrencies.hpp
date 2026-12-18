#pragma once

#include <Geode/cocos/cocoa/CCGeometry.h>

// Better Gauntlets currencies (crystals and gauntlet coins) shown through the Currency Reward API

namespace gauntlet_currency {

// Queues the crystals earned for a custom gauntlet level, shown on the EndLevelLayer.
// previousTotal: crystals the player had before this reward.
void queueLevelCrystals(int previousTotal, int reward);

// Queues the gauntlet chest reward: the coins earned, plus the crystal total.
// Call after the coins have been added to the player's total.
void queueChestReward(int rewardCoins);

// True while the chest reward is still queued, i.e. no reward layer has shown it yet.
bool chestRewardPending();

// Takes the chest reward out of the queue, so a later reward layer does not show it.
void clearChestReward();

// Shows the queued chest reward on its own reward layer, bursting from position (screen space).
// Used when the chest opened without creating a reward layer of its own.
void showPendingChestReward(cocos2d::CCPoint position);

}
