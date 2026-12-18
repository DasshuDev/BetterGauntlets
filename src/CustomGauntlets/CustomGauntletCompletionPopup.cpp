#include "CustomGauntletCompletionPopup.hpp"
#include "GUI/CCControlExtension/CCScale9Sprite.h"
#include "Geode/cocos/CCDirector.h"
#include "Geode/cocos/actions/CCActionEase.h"
#include "Geode/cocos/actions/CCActionInterval.h"
#include "ccTypes.h"
#include <Geode/binding/RewardUnlockLayer.hpp>
#include <Geode/binding/RewardsPage.hpp>
#include <Geode/modify/GJChestSprite.hpp>
#include <Geode/modify/RewardUnlockLayer.hpp>
#include "../Data/CustomGauntletManager.hpp"
#include "../Data/GauntletCurrencies.hpp"

namespace {
    Ref<GJChestSprite> activeChestSprite;

    // the chest opened by the completion popup, and the coins it shows
    Ref<RewardUnlockLayer> activeUnlockLayer;
    int activeRewardCoins = 0;

    // same 24px target the old CurrencyRewardLayer restyle used for the reveal icons
    void fitSprite(CCSprite* sprite, float targetSize = 24.f) {
        float maxDim = std::max(sprite->getContentWidth(), sprite->getContentHeight());
        if (maxDim > 0.f) sprite->setScale(targetSize / maxDim);
    }

    // icon + count that rises in above the opened chest, standing in for the vanilla item reveal
    void addRevealItem(CCNode* parent, char const* spriteFile, int count, CCPoint position, float delay) {
        auto icon = CCSprite::create(spriteFile);
        if (!icon) return;
        fitSprite(icon);
        icon->setPosition(position);
        icon->setOpacity(0);
        parent->addChild(icon, 20);

        auto label = CCLabelBMFont::create(fmt::format("x{}", count).c_str(), "bigFont.fnt");
        label->setScale(0.45f);
        label->setPosition({position.x, position.y - 20.f});
        label->setOpacity(0);
        parent->addChild(label, 20);

        for (CCNode* node : {static_cast<CCNode*>(icon), static_cast<CCNode*>(label)}) {
            node->setPositionY(node->getPositionY() - 15.f);
            node->runAction(CCSequence::create(
                CCDelayTime::create(delay),
                CCSpawn::create(
                    CCFadeIn::create(0.25f),
                    CCEaseExponentialOut::create(CCMoveBy::create(0.5f, {0, 15.f})),
                    nullptr
                ),
                nullptr
            ));
        }
    }
}

class $modify(CGCPRewardUnlockLayer, RewardUnlockLayer) {
    void playRewardEffect() {
        RewardUnlockLayer::playRewardEffect();
        if (this != activeUnlockLayer || activeRewardCoins <= 0) return;

        CCPoint chestWorld = CCDirector::get()->getWinSize() / 2;
        if (m_chestSprite && m_chestSprite->getParent()) {
            chestWorld = m_chestSprite->getParent()->convertToWorldSpace(m_chestSprite->getPosition());
        }

        if (m_mainLayer) {
            auto chestLocal = m_mainLayer->convertToNodeSpace(chestWorld);
            addRevealItem(m_mainLayer, "GR_gauntletCoin_001.png"_spr, activeRewardCoins, {chestLocal.x - 45.f, chestLocal.y + 65.f}, 0.45f);
            addRevealItem(m_mainLayer, "GR_crystal_001.png"_spr, activeRewardCoins, {chestLocal.x + 45.f, chestLocal.y + 65.f}, 0.65f);
        }

        // the reward item carries no vanilla currency; if the game made no reward layer for it,
        // the coins are still queued, so show them on a layer of their own
        Ref<RewardUnlockLayer> self = this;
        this->runAction(CCSequence::create(
            CCDelayTime::create(1.f),
            CallFuncExt::create([self, chestWorld] {
                if (self != activeUnlockLayer) return;
                if (gauntlet_currency::chestRewardPending()) {
                    log::debug("Chest opened without a reward layer, showing the coins on their own");
                    gauntlet_currency::showPendingChestReward(chestWorld);
                }
            }),
            nullptr
        ));
    }
};

class $modify(CGCPChestSprite, GJChestSprite) {
    void switchToState(ChestSpriteState state, bool noGlow) {
        GJChestSprite::switchToState(state, noGlow);

        int childCount = static_cast<int>(this->getChildrenCount());

        if (this != activeChestSprite) return;
        if (static_cast<int>(state) != 4) return;

        static const char* KnownFrames[] = {
            "chest_02_01_001.png",
            "chest_02_02_001.png",
            "chest_02_03_001.png",
            "chest_02_03_back_001.png",
            "chest_02_03_glow_001.png",
            "chest_02_04_001.png",
            "chest_02_04_back_001.png",
            "chest_02_04_glow_001.png",
        };
        auto frameCache = CCSpriteFrameCache::sharedSpriteFrameCache();

        for (int i = 0; i < std::min(childCount, 9); i++) {
            auto colors = static_cast<CCSprite*>(this->getChildByIndex(i));
            if (!colors) continue;

            switch (i) {
                case 3: colors->setColor({255, 200, 0}); break;
                case 4: colors->setColor({170, 120, 0}); break;
                case 5:
                case 6:
                case 7:
                case 8: colors->setColor({84, 84, 84}); break;
                default: break;
            }
        }
    }
};

namespace {

    struct ChestFrameOverride {
        std::string vanillaName;
        std::string customName;
    };

    // replace chest sprites with GR chest sprites
    const std::vector<ChestFrameOverride> ChestFrameOverrides = {
        {"chest_02_02_001.png", "GR_chest_01_001.png"_spr},
        {"chest_02_03_001.png", "GR_chest_02_001.png"_spr},
        {"chest_02_03_glow_001.png", "chest_09_03_glow_001.png"},
        {"chest_02_04_001.png", "GR_chest_03_001.png"_spr},
        {"chest_02_04_back_001.png", "GR_chest_04_001.png"_spr},
        {"chest_02_04_glow_001.png", "chest_09_04_glow_001.png"},
    };

    std::unordered_map<std::string, Ref<CCSpriteFrame>> m_originalChestFrames;

    void applyCustomChestFrames() {
        auto cache = CCSpriteFrameCache::sharedSpriteFrameCache();
        for (auto const& override_ : ChestFrameOverrides) {
            auto customFrame = cache->spriteFrameByName(override_.customName.c_str());
            if (!customFrame) continue;

            if (!m_originalChestFrames.count(override_.vanillaName)) {
                if (auto original = cache->spriteFrameByName(override_.vanillaName.c_str())) {
                    m_originalChestFrames[override_.vanillaName] = original;
                }
            }

            cache->addSpriteFrame(customFrame, override_.vanillaName.c_str());
        }
    }

    void restoreVanillaChestFrames() {
        auto cache = CCSpriteFrameCache::sharedSpriteFrameCache();
        for (auto& [frameName, frame] : m_originalChestFrames) {
            cache->addSpriteFrame(frame, frameName.c_str());
        }
        m_originalChestFrames.clear();
    }

    CCFiniteTimeAction* popInLeadAction() {
        return CCSequence::create(
            CCScaleBy::create(0, 0.5),
            CCEaseExponentialOut::create(CCScaleBy::create(1.5, 2)),
            CCDelayTime::create(0.4),
            CCEaseExponentialIn::create(CCScaleBy::create(0.5, 1.4)),
            nullptr
        );
    }

    CCFiniteTimeAction* popInSettleAction() {
        return CCEaseExponentialOut::create(
            CCScaleBy::create(1.5, 1/1.4)
        );
    }

    CCFiniteTimeAction* popInAction() {
        return CCSequence::create(
            popInLeadAction(),
            popInSettleAction(),
            nullptr
        );
    }

    void playPlaqueSfx() {
        auto FMOD = FMODAudioEngine::get();
        auto sfx = FMOD->playEffect("unlockPath.ogg");
        FMOD->setChannelVolume(sfx, AudioTargetType::SFXChannel, FMOD->m_sfxVolume);
    }

    CCFiniteTimeAction* tintFlashAction(ccColor3B color) {
        return CCSequence::create(
            CCDelayTime::create(2.4),
            CCTintTo::create(0, 255, 255, 255),
            CCTintTo::create(1.5, color.r, color.g, color.b),
            nullptr
        );
    }

    CCFiniteTimeAction* scaleDown() {
        return CCSequence::create(
            CCDelayTime::create(2.4),
            CCEaseExponentialIn::create(CCScaleTo::create(1.25, 0.375)),
            nullptr
        );
    }

    CCFiniteTimeAction* fadeOut() {
        return CCSequence::create(
            CCDelayTime::create(2.4),
            CCFadeTo::create(1, 0),
            nullptr
        );
    }

    CCFiniteTimeAction* labelFadeOut() {
        return CCSequence::create(
            CCDelayTime::create(3),
            CCFadeTo::create(1, 0),
            nullptr
        );
    }

    ccColor4F toColor4F(ccColor3B color, float alpha = 1.f) {
        return { color.r / 255.f, color.g / 255.f, color.b / 255.f, alpha };
    }

    CCFiniteTimeAction* floatInAction(float riseDistance = 25.f, float duration = 1) {
        return CCSpawn::create(
            CCFadeIn::create(duration),
            CCEaseExponentialOut::create(CCMoveBy::create(duration, {0, riseDistance})),
            nullptr
        );
    }

    template <typename T>
    void prepareFloatIn(T* node, float riseDistance = 15.f) {
        node->setOpacity(0);
        node->setPositionY(node->getPositionY() - riseDistance);
    }

    CCParticleSystemQuad* burstParticles(ccColor3B color) {
        auto burst = GameToolbox::particleFromString(
            "100a0a1.5a0.67a-1a-180a180a0a0a200a200a0a0a-2000a0a0a0a5a0a0a62a1a0a1a0a1a0a1a0.15a0a0a0a87a1a0a1a0a1a0a0.15a0.05a0a0a0.5a0.35a70a0a250a125a0a0a1a2a1a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a2a0a0",
            NULL, false);
        burst->setStartColor(toColor4F(color));
        burst->setEndColor(toColor4F(color, 0.f));

        return burst;
    }

    CCScale9Sprite* findScale9Sprite(CCNode* root) {
        if (!root) return nullptr;
        if (auto self = typeinfo_cast<extension::CCScale9Sprite*>(root)) return self;
        if (auto children = root->getChildren()) {
            for (auto obj : CCArrayExt<CCNode*>(children)) {
                if (auto found = findScale9Sprite(obj)) return found;
            }
        }
        return nullptr;
    }

    void restyleRewardUnlockLayer(RewardUnlockLayer* unlockLayer) {
        activeChestSprite = unlockLayer->m_chestSprite;

        if (auto bg = findScale9Sprite(unlockLayer)) {
            bg->setVisible(false);

            auto newBG = NineSlice::create("GJ_square05.png");
            newBG->setContentSize(bg->getContentSize());
            newBG->setPosition(bg->getPosition());
            if (auto parent = bg->getParent()) parent->addChild(newBG);
            bg->removeFromParent();
        }
    }

}

void CustomGauntletCompletionPopup::onClose(CCObject* sender) {
    restoreVanillaChestFrames();
    activeChestSprite = nullptr;
    activeUnlockLayer = nullptr;
    activeRewardCoins = 0;
    // closed before the chest was opened: don't let the coins show up on some later reward layer
    gauntlet_currency::clearChestReward();
    Popup::onClose(sender);
}

CustomGauntletCompletionPopup* CustomGauntletCompletionPopup::create(CustomGauntletData const& data, int rewardCoins, CCTexture2D* iconTexture) {
    auto ret = new CustomGauntletCompletionPopup();
    if (ret && ret->init(data, rewardCoins, iconTexture)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CustomGauntletCompletionPopup::init(CustomGauntletData const& data, int rewardCoins, CCTexture2D* iconTexture) {

    CCSize winSize = CCDirector::get()->getWinSize();
    if (!Popup::init(winSize.width - 30, winSize.height - 30, "GJ_square05.png")) return false;

    m_bgSprite->setVisible(false);
    m_closeBtn->setOpacity(0);
    m_noElasticity = true;

    this->setOpacity(215);

    auto spriteFrameCache = CCSpriteFrameCache::sharedSpriteFrameCache();
    spriteFrameCache->addSpriteFramesWithFile("GJ_ShopSheet.plist");
    applyCustomChestFrames();

    std::string name = data.name;
    ccColor3B titleColor = data.nameColor;
    ccColor3B highlightColor = data.accentColor2;
    
    Ref<CCSpriteFrame> iconFrame;
    if (iconTexture) {
        iconFrame = CCSpriteFrame::createWithTexture(
            iconTexture, {{0, 0}, iconTexture->getContentSize()}
        );
    }

    // drives the chest opening only: it carries no vanilla currency, the coins and crystals
    // are queued through the Currency Reward API when the chest is shown
    Ref<GJRewardItem> reward;
    if (rewardCoins > 0) {
        reward = GJRewardItem::createSpecial(
            static_cast<GJRewardType>(0), 0, 0,
            static_cast<SpecialRewardItem>(0), 0,
            static_cast<SpecialRewardItem>(0), 0,
            0, 0
        );
    }

    auto node = CCNode::create();
    node->setID("plaque-node");
    node->setPosition(CCDirector::get()->getWinSize() / 2);
    this->addChild(node);

    auto plaqueBase = CCSprite::createWithSpriteFrameName("GR_plaqueBase_001.png"_spr);
    if (plaqueBase) {
        plaqueBase->setID("plaque-base");
        plaqueBase->setColor({80, 80, 80});
        node->addChild(plaqueBase, 0);
    }

    auto plaqueAccent = CCSprite::createWithSpriteFrameName("GR_plaqueAccent_001.png"_spr);
    if (plaqueAccent) {
        plaqueAccent->setID("plaque-accent");
        plaqueAccent->setColor({0, 0, 0});
        plaqueAccent->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        plaqueAccent->setOpacity(128);
        node->addChild(plaqueAccent, 1);
    }

    auto titleLabel = CCLabelBMFont::create(fmt::format("The {} Gauntlet", name).c_str(), "bigFont.fnt");
    titleLabel->setID("completion-title");
    titleLabel->setScale(0.8);
    titleLabel->setPositionY(-55);
    prepareFloatIn(titleLabel);
    node->addChild(titleLabel, 3);

    auto completeLabel = CCLabelBMFont::create("Completed!", "goldFont.fnt");
    completeLabel->setID("completion-label");
    completeLabel->setScale(0.65);
    completeLabel->setPositionY(-75);
    prepareFloatIn(completeLabel);
    node->addChild(completeLabel, 3);

    auto gauntletFrame = CCSpriteGrayscale::createWithSpriteFrame(iconFrame);
    if (gauntletFrame) {
        gauntletFrame->setID("grey-frame");
        gauntletFrame->setColor({128, 128, 128});
        gauntletFrame->setScale(1.25 * CustomGauntletManager::iconScale());
        node->addChild(gauntletFrame, 2);
    }

    auto gauntletFrameShadow = CCSprite::createWithSpriteFrame(iconFrame);
    if (gauntletFrameShadow) {
        gauntletFrameShadow->setColor({0, 0, 0});
        gauntletFrameShadow->setOpacity(75);
        gauntletFrameShadow->setID("gauntlet-frame");
        gauntletFrameShadow->setPositionY(-10);
        float frameScale = 1.25 * CustomGauntletManager::iconScale();
        gauntletFrameShadow->setScaleX(frameScale);
        gauntletFrameShadow->setScaleY(frameScale * 1.2);
        node->addChild(gauntletFrameShadow, 1);
    }
    
    if (plaqueBase && plaqueAccent && gauntletFrame && gauntletFrameShadow && node) {
        plaqueBase->runAction(CCSpawn::create(
            popInAction(),
            tintFlashAction(highlightColor),
            CCSequence::create(
                CCDelayTime::create(3),
                CCSpawn::create(
                    fadeOut(),
                    nullptr
                ),
                nullptr
            ),
            nullptr
        ));
        plaqueAccent->runAction(CCSpawn::create(
            popInAction(),
            tintFlashAction(titleColor),
            CCSequence::create(
                CCDelayTime::create(3),
                CCSpawn::create(
                    fadeOut(),
                    nullptr
                ),
                nullptr
            ),
            nullptr
        ));
        gauntletFrame->runAction(CCSpawn::create(
            popInAction(),
            CCSequence::create(
                CCDelayTime::create(3),
                CCSpawn::create(
                    fadeOut(),
                    nullptr
                ),
                nullptr
            ),
            nullptr
        ));
        gauntletFrameShadow->runAction(CCSpawn::create(
            popInAction(),
            CCSequence::create(
                CCDelayTime::create(3),
                CCSpawn::create(
                    fadeOut(),
                    nullptr
                ),
                nullptr
            ),
            nullptr
        ));
        node->runAction(CCSpawn::create(
            CCSequence::create(
                CCDelayTime::create(2.75),
                CCSpawn::create(
                    scaleDown(),
                    nullptr
                ),
                nullptr
            ),
            nullptr
        ));

        node->runAction(CCSequence::create(
            CCDelayTime::create(2.4),
            CallFuncExt::create([this, node, titleColor, highlightColor, gauntletFrame, iconFrame, titleLabel, completeLabel] {
                auto burstA = burstParticles(titleColor);
                burstA->setOpacity(128);
                burstA->setID("tint-burst");
                node->addChild(burstA, -1);

                auto burstB = burstParticles(highlightColor);
                burstB->setScale(0.85);
                burstB->setID("tint-burst");
                node->addChild(burstB, -1);

                titleLabel->runAction(CCSequence::create(
                    CCDelayTime::create(1.15),
                    floatInAction(),
                    nullptr
                ));
                titleLabel->runAction(CCSpawn::create(
                    labelFadeOut(),
                    nullptr
                ));
                completeLabel->runAction(CCSequence::create(
                    CCDelayTime::create(1.35),
                    floatInAction(),
                    nullptr
                ));
                completeLabel->runAction(CCSpawn::create(
                    labelFadeOut(),
                    nullptr
                ));

                auto coloredFrame = CCSprite::createWithSpriteFrame(iconFrame);
                if (coloredFrame) {
                    coloredFrame->setID("colored-frame");
                    coloredFrame->setPosition(gauntletFrame->getPosition());
                    coloredFrame->setScale(gauntletFrame->getScale());
                    coloredFrame->runAction(popInSettleAction());
                    coloredFrame->runAction(labelFadeOut());
                    node->addChild(coloredFrame, 2);
                }
                gauntletFrame->removeFromParent();
            }),
            nullptr
        ));

        if (reward) {
            this->runAction(CCSequence::create(
                CCDelayTime::create(6.5),
                CallFuncExt::create([this, reward, rewardCoins] {

                    gauntlet_currency::queueChestReward(rewardCoins);

                    auto rewardsPage = RewardsPage::create();
                    auto unlockLayer = RewardUnlockLayer::create(2, rewardsPage);
                    if (!unlockLayer || !unlockLayer->showCollectReward(reward)) {
                        // no chest, but still show what was earned
                        log::warn("Could not show the gauntlet chest, showing the reward on its own");
                        gauntlet_currency::showPendingChestReward(CCDirector::get()->getWinSize() / 2);
                        return;
                    }

                    activeUnlockLayer = unlockLayer;
                    activeRewardCoins = rewardCoins;
                    restyleRewardUnlockLayer(unlockLayer);

                    if (auto innerLayer = unlockLayer->getChildByIndex(0)) {
                        int cornerCount = static_cast<int>(innerLayer->getChildrenCount());
                        for (int i = 0; i < cornerCount; i++) {
                            auto corner = typeinfo_cast<CCSpriteWithHue*>(innerLayer->getChildByIndex(i));
                            if (!corner) continue;
                            auto newCorner = CCSprite::createWithSpriteFrameName("GR_rewardCorner_001.png"_spr);
                            newCorner->setID(fmt::format("corner-{}", i));
                            innerLayer->addChild(newCorner);

                            switch (i) {
                                case 0: {
                                    newCorner->setPosition({corner->getPositionX() - 1, corner->getPositionY() - 1.25f});
                                    break;
                                }
                                case 1: {
                                    newCorner->setPosition({corner->getPositionX() - 1, corner->getPositionY() + 1.25f});
                                    newCorner->setFlipY(true);
                                    break;
                                }
                                case 2: {
                                    newCorner->setPosition({corner->getPositionX() + 1, corner->getPositionY() + 1.25f});
                                    newCorner->setFlipY(true);
                                    newCorner->setFlipX(true);
                                    break;
                                }
                                case 3: {
                                    newCorner->setPosition({corner->getPositionX() + 1, corner->getPositionY() - 1.25f});
                                    newCorner->setFlipX(true);
                                    break;
                                }
                                default: break;
                            }
                            corner->setVisible(false);
                        }
                    } else {
                    }
                    this->addChild(unlockLayer, 200);
                }),
                nullptr
            ));
        }
        playPlaqueSfx();
    }

    {
        CCParticleSystemQuad* inner = GameToolbox::particleFromString(
            "250a1.5a2a0a125a-180a180a0a0a300a300a0a0a-1000a250a0a0a0a0a0a62a1a0a1a0a1a0a0.35a0.15a2a5a0a87a1a0a1a0a1a0a0.15a0.05a0.2a0a0.5a0.15a75a25a0a0a0a0a0a2a1a0a0a0a0a0a3.5a0a0a0a0a0a0a0a0a-1a0a0a0",
            NULL,
            false
        );
        inner->setID("inner-particles");
        node->addChild(inner, -1);
    }

    return true;
}
