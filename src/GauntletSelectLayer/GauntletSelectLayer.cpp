#include "GauntletSelectLayer.hpp"
#include "../APIs/GauntletManagerCache.hpp"
#include "../CustomGauntlets/CustomGauntletLayer.hpp"
#include "../CustomGauntlets/CustomGauntletNode.hpp"
#include "../Data/CustomGauntletManager.hpp"
#include "../Hooks/DialogIcons/DialogIcons.hpp"
#include "../Hooks/UnreleasedGauntlets/UnreleasedGauntlets.hpp"
#include "../Managers/GauntletManagerPopup.hpp"
#include "../Managers/LeaderboardPopup.hpp"
#include "GauntletInfoPopup.hpp"
#include <Geode/Geode.hpp>
#include <Geode/Loader.hpp>
#include <Geode/binding/DialogObject.hpp>
#include <Geode/ui/Layout.hpp>
#include <Geode/ui/SimpleAxisLayout.hpp>
#include <alphalaneous.alphas-ui-pack/include/API.hpp>
#include <dankmeme.argon/argon.hpp>
#include <cctype>

using namespace geode::prelude;

namespace {

// Fades whatever is drawn with it out towards the left and right screen edges.
// textured: for sprites, batch nodes and particles (position/texCoord/color);
// otherwise for color-only nodes such as CCLayerColor/CCLayerGradient (position/color).
CCGLProgram* createFade(bool textured, float left, float right, float fadeWidth, float screenWidth) {
    constexpr auto vertex = R"(
        #ifndef GL_ES
        #define mediump
        #define lowp
        #endif
        attribute vec4 a_position;
        attribute vec4 a_color;
        varying lowp vec4 v_color;
        varying mediump float v_screenX;
        #ifdef FADE_TEXTURED
        attribute vec2 a_texCoord;
        varying mediump vec2 v_texCoord;
        #endif

        void main() {
            gl_Position = CC_MVPMatrix * a_position;
            v_color = a_color;
            v_screenX = gl_Position.x / gl_Position.w;
            #ifdef FADE_TEXTURED
            v_texCoord = a_texCoord;
            #endif
        }
    )";
    constexpr auto fragment = R"(
        #ifdef GL_ES
        precision mediump float;
        #else
        #define mediump
        #define lowp
        #endif
        varying lowp vec4 v_color;
        varying mediump float v_screenX;
        uniform vec2 u_edges;
        uniform float u_fadeWidth;
        #ifdef FADE_TEXTURED
        varying mediump vec2 v_texCoord;
        uniform sampler2D CC_Texture0;
        #endif

        void main() {
            float distanceToEdge = min(v_screenX - u_edges.x, u_edges.y - v_screenX);
            float opacity = smoothstep(0.0, u_fadeWidth, distanceToEdge);
            #ifdef FADE_TEXTURED
            // textures are premultiplied, so scale every channel
            gl_FragColor = texture2D(CC_Texture0, v_texCoord) * v_color * opacity;
            #else
            // color layers blend with SRC_ALPHA, so only the alpha fades
            gl_FragColor = vec4(v_color.rgb, v_color.a * opacity);
            #endif
        }
    )";

    std::string prefix = textured ? "#define FADE_TEXTURED\n" : "";
    auto vertexSource = prefix + vertex;
    auto fragmentSource = prefix + fragment;

    auto program = new CCGLProgram();
    program->autorelease();
    if (!program->initWithVertexShaderByteArray(vertexSource.c_str(), fragmentSource.c_str())) {
        log::error("Fade shader failed to compile (textured={})", textured);
        return nullptr;
    }
    program->addAttribute("a_position", kCCVertexAttrib_Position);
    program->addAttribute("a_color", kCCVertexAttrib_Color);
    if (textured) program->addAttribute("a_texCoord", kCCVertexAttrib_TexCoords);
    if (!program->link()) {
        log::error("Fade shader failed to link (textured={})", textured);
        return nullptr;
    }
    program->updateUniforms();
    program->use();
    float toClip = 2.f / screenWidth;
    program->setUniformLocationWith2f(program->getUniformLocationForName("u_edges"),
        left * toClip - 1.f, right * toClip - 1.f);
    program->setUniformLocationWith1f(program->getUniformLocationForName("u_fadeWidth"), fadeWidth * toClip);
    return program;
}

void applyFade(CCNode* node, CCGLProgram* textured, CCGLProgram* colored) {
    if (!node) return;

    // labels (CCLabelBMFont) and NineSlice draw every child through their batch node's shader,
    // so the batch node is what needs it; its children are all batched sprites
    if (typeinfo_cast<CCSpriteBatchNode*>(node)) {
        if (textured) node->setShaderProgram(textured);
        return;
    }

    // NineSlice hides its batch node from getChildren(), so the recursion below never reaches it
    if (auto nineSlice = typeinfo_cast<NineSlice*>(node)) {
        if (auto batch = nineSlice->getBatchNode(); batch && textured) batch->setShaderProgram(textured);
    }

    if (typeinfo_cast<CCLayerColor*>(node)) {
        if (colored) node->setShaderProgram(colored);
    } else if (typeinfo_cast<CCSprite*>(node) || typeinfo_cast<CCParticleSystemQuad*>(node)) {
        if (textured) node->setShaderProgram(textured);
    }

    for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
        applyFade(child, textured, colored);
    }
}

}

// create / scene

CCScene *BetterGauntletSelectLayer::scene() {
    auto layer = BetterGauntletSelectLayer::create();
    if (!layer)
        return nullptr;
    auto sc = CCScene::create();
    sc->addChild(layer);
    return sc;
}

BetterGauntletSelectLayer::~BetterGauntletSelectLayer() {
    auto glm = GameLevelManager::get();
    if (glm->m_levelManagerDelegate == this)
        glm->m_levelManagerDelegate = nullptr;
    if (m_gauntletPacks) {
        m_gauntletPacks->release();
        m_gauntletPacks = nullptr;
    }
}

BetterGauntletSelectLayer *BetterGauntletSelectLayer::create() {
    auto ret = new BetterGauntletSelectLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

    // init

bool BetterGauntletSelectLayer::init() {
    if (!CCLayer::init())
        return false;

    setKeypadEnabled(true);
    setKeyboardEnabled(true);

    GauntletManagerCache::get()->refresh();

    auto GDUtils = Loader::get()->getLoadedMod("gdutilsdevs.gdutils");
    if (GDUtils) {
        auto settingVal = GDUtils->getSettingValue<bool>("gauntletDesign");
        if (settingVal)
        GDUtils->setSettingValue<bool>("gauntletDesign", false);
    }

    CCSpriteFrameCache::sharedSpriteFrameCache()->addSpriteFramesWithFile(
        "GauntletSheet.plist");

    buildBackground();
    buildDecorations();
    buildMenus();

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    auto spinner = CCSprite::create("loadingCircle.png");
    spinner->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
    spinner->runAction(CCRepeatForever::create(CCRotateBy::create(1.0f, 360.0f)));
    spinner->setPosition(winSize / 2);
    spinner->setID("loading-circle");
    m_loadingCircle = spinner;
    this->addChild(m_loadingCircle, 10);

    // Fetch gauntlets from RobTop servers
    GameLevelManager::get()->m_levelManagerDelegate = this;
    GameLevelManager::get()->getGauntlets();

    buildCustomList();

    checkManagerStatus();

    return true;
}

    // Background

void BetterGauntletSelectLayer::buildBackground() {
    auto director = CCDirector::sharedDirector();
    auto winSize = director->getWinSize();

    auto bg = CCSprite::create("GJ_gradientBG.png");
    if (bg) {
        bg->setID("background");
        bg->setColor(ccc3(34, 34, 34));
        bg->setPosition({0, 0});
        bg->setAnchorPoint({0, 0});
        float scaleX = winSize.width / bg->getContentWidth();
        float scaleY = winSize.height / bg->getContentHeight();
        bg->setScale(std::max(scaleX, scaleY));
        this->addChild(bg, -99);
    }

    // Floor
    auto floor =
        CCSprite::createWithSpriteFrameName("gauntletGround_001.png"_spr);
    if (floor) {
        floor->setID("menu-floor"_spr);
        auto floorSize = floor->getContentSize();
        float scaleX = winSize.width / floorSize.width;
        float scaleY = winSize.height / floorSize.height;
        float scale = std::min(scaleX, scaleY);
        floor->setScale(scale);
        floor->setPosition(ccp(winSize.width / 2, floorSize.height * scale / 2));
        floor->setAnchorPoint(ccp(0.5, 0.5));
        floor->setColor({175, 175, 175});
        this->addChild(floor, -2);
    }

    // Corners
    auto TLCornerNew =
        CCSpriteGrayscale::createWithSpriteFrameName("GJ_sideArt_001.png");
    if (TLCornerNew) {
        TLCornerNew->setID("top-left-corner"_spr);
        TLCornerNew->setPosition(
            ccp(director->getScreenLeft() - 1, director->getScreenTop() + 1));
        TLCornerNew->setAnchorPoint(ccp(0, 1));
        TLCornerNew->setFlipY(true);
        TLCornerNew->setColor({67, 67, 67});
        this->addChild(TLCornerNew);
    }
    auto TRCornerNew =
        CCSpriteGrayscale::createWithSpriteFrameName("GJ_sideArt_001.png");
    if (TRCornerNew) {
        TRCornerNew->setID("top-right-corner"_spr);
        TRCornerNew->setPosition(
            ccp(director->getScreenRight() + 1, director->getScreenTop() + 1));
        TRCornerNew->setAnchorPoint(ccp(1, 1));
        TRCornerNew->setFlipY(true);
        TRCornerNew->setFlipX(true);
        TRCornerNew->setColor({67, 67, 67});
        this->addChild(TRCornerNew);
    }
}

    // Decorations

void BetterGauntletSelectLayer::buildDecorations() {
    auto director = CCDirector::sharedDirector();
    auto winSize = director->getWinSize();

    // Chains
    auto decoParentNode = CCNode::create();
    decoParentNode->setID("background-decoration"_spr);
    decoParentNode->setPosition(0, 0);
    this->addChild(decoParentNode, -1);

    auto chainParentNode = CCNode::create();
    chainParentNode->setID("chain-parent"_spr);
    chainParentNode->setPosition(0, 0);
    decoParentNode->addChild(chainParentNode);

    for (int c = 0; c < 4; c++) {
        auto chain = CCSprite::createWithSpriteFrameName("chain_01_001.png");
        chain->setID(fmt::format("chain-{}", c + 1));
        chain->setColor({10, 10, 10});
        chain->setPosition(ccp(0, 0));
        chain->setRotation(180);
        chainParentNode->addChild(chain);
    }

    if (auto chain1 = chainParentNode->getChildByID("chain-1")) {
        chain1->setScale(2.0);
        static_cast<CCSprite *>(chain1)->setOpacity(255);
        chain1->setPosition(
            ccp(director->getScreenLeft() + 50, director->getScreenTop() - 70));
    }
    if (auto chain2 = chainParentNode->getChildByID("chain-2")) {
        chain2->setScale(1.65);
        static_cast<CCSprite *>(chain2)->setOpacity(200);
        chain2->setPosition(
            ccp(director->getScreenRight() - 40, director->getScreenTop() - 55));
    }
    if (auto chain3 = chainParentNode->getChildByID("chain-3")) {
        static_cast<CCSprite *>(chain3)->setOpacity(127);
        chain3->setPosition(
            ccp(director->getScreenRight() - 100, director->getScreenTop() - 26));
    }
    if (auto chain4 = chainParentNode->getChildByID("chain-4")) {
        chain4->setScale(0.75);
        static_cast<CCSprite *>(chain4)->setOpacity(80);
        chain4->setPosition(
            ccp(director->getScreenLeft() + 90, director->getScreenTop() - 24));
    }

    // Background particles
    auto enableParticles = Mod::get()->getSettingValue<bool>("enable-background-particles");
    if (enableParticles) {
        CCParticleSystemQuad *bgParticlesA = GameToolbox::particleFromString(
            "100a-1a4a2a16a90a90a0a0a300a0a128a-25a0a60a0a0a400a0a90a60a0a0a0a0a0a0a0.05a0.02a400a0a90a67a0a0a0a0a0a0a0a0.05a1a0a0.5a0a0a0a0a0a0a0a0a2a0a0a0a0a182a0a1.8a0a0a0a0a0a0a0a0a0a0a0a0",
            NULL,
            false
        );
        if (bgParticlesA) {
        bgParticlesA->setPosition(
            ccp(winSize.width / 2, director->getScreenBottom() + 10));
        bgParticlesA->setZOrder(-2);
        this->addChild(bgParticlesA);
        }

        CCParticleSystemQuad *bgParticlesB = GameToolbox::particleFromString(
            "100a-1a1.75a0a20a90a90a0a0a300a0a0a- 77a0a0a0a0a5a3a0a60a0a0a0a0a0a0a1a0a2a0a0a67a0a0a0a0a0a0a1a0a0a0a0.2a0a0a0a0a0a0a0a0a2a0a0a0a0a0a0a-1a0a0a0a0a0a0a0a0a0a0a0a0",
            NULL,
            false
        );
        if (bgParticlesB) {
            bgParticlesB->setPosition(ccp(winSize.width / 2, director->getScreenTop() + 10));
            bgParticlesB->setZOrder(-2);
            this->addChild(bgParticlesB);
        }
    }
}

    // Menus

void BetterGauntletSelectLayer::buildMenus() {
    auto director = CCDirector::sharedDirector();
    auto winSize = director->getWinSize();

    // Back button
    auto backMenu = CCMenu::create();
    backMenu->setID("back-menu");
    backMenu->setPosition(24, director->getScreenTop() - 23);
    backMenu->setContentWidth(32.5);
    backMenu->setContentHeight(125);
    this->addChild(backMenu, 1);

    auto backSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
    auto backBtn = CCMenuItemSpriteExtra::create(
        backSpr,
        this,
        menu_selector(BetterGauntletSelectLayer::onBack)
    );
    backMenu->addChild(backBtn);

    if (PlatformToolbox::isControllerConnected()) {
        auto controllerBtn = CCSprite::createWithSpriteFrameName("controllerBtn_B_001.png");
        controllerBtn->setID("controller-back-hint");
        controllerBtn->setPosition({backBtn->getPositionX(), backBtn->getPositionY() - 30});
        controllerBtn->setScale(0.7);
        controllerBtn->setZOrder(1);
        backMenu->addChild(controllerBtn);
    }

    // Top-right menu
    auto TRMenu = CCMenu::create();
    TRMenu->setID("top-right-menu");
    TRMenu->setPosition(director->getScreenRight() - 24, director->getScreenTop() - 6.5);
    TRMenu->setContentHeight(125);
    TRMenu->ignoreAnchorPointForPosition(false);
    TRMenu->setAnchorPoint({0.5, 1});
    TRMenu->setLayout(ColumnLayout::create()
        ->setAxisReverse(false)
        ->setAxisAlignment(AxisAlignment::Start)
        ->setGap(5.0)
        ->setAutoGrowAxis(true));
    this->addChild(TRMenu, 1);

    // Bottom-left menu (info + discord)
    auto BLMenu = CCMenu::create();
    BLMenu->setID("bottom-left-menu");
    BLMenu->setAnchorPoint({0.5, 0});
    BLMenu->setPosition({director->getScreenLeft() + 24, 6.5});
    BLMenu->setLayout(ColumnLayout::create()->setAutoGrowAxis(true));
    this->addChild(BLMenu, 1);

    auto infoSpr = CCSprite::createWithSpriteFrameName("GJ_infoBtn_001.png");
    infoSpr->setScale(0.75);
    auto infoBtn = CCMenuItemSpriteExtra::create(
        infoSpr,
        this,
        menu_selector(BetterGauntletSelectLayer::onNewInfo)
    );
    infoBtn->setID("info-button"_spr);
    BLMenu->addChild(infoBtn);

    auto discordIcon = CCSprite::create("GR_discord_02_001.png"_spr);
    discordIcon->setScale(0.65);
    auto discordSpr = CircleButtonSprite::create( discordIcon, CircleBaseColor::Green, CircleBaseSize::Medium);
    discordSpr->setScale(0.75);
    auto discordBtn = CCMenuItemSpriteExtra::create(
        discordSpr,
        this,
        menu_selector(BetterGauntletSelectLayer::onDiscord)
    );
    discordBtn->setID("discord-button"_spr);
    BLMenu->addChild(discordBtn);
    BLMenu->updateLayout();

    auto kofiIcon = CCSprite::create("GR_kofi_001.png"_spr);
    auto kofiSpr = CircleButtonSprite::create(kofiIcon, CircleBaseColor::Green, CircleBaseSize::Medium);
    kofiSpr->setScale(0.75);
    auto kofiBtn = CCMenuItemSpriteExtra::create(
        kofiSpr,
        this,
        menu_selector(BetterGauntletSelectLayer::onKofi)
    );
    kofiBtn->setID("kofi-button"_spr);
    kofiIcon->setScale(kofiIcon->getScale() * 1.25);
    BLMenu->addChild(kofiBtn);
    BLMenu->updateLayout();

    // Bottom-right menu (refresh)
    auto BRMenu = CCMenu::create();
    BRMenu->setID("bottom-right-menu");
    BRMenu->setAnchorPoint({0.5, 0});
    BRMenu->setPosition({director->getScreenRight() - 24, 6.5});
    BRMenu->setLayout(ColumnLayout::create()
        ->setAxisReverse(false)
        ->setAxisAlignment(AxisAlignment::Start)
        ->setGap(5.0)
        ->setAutoGrowAxis(true));
    this->addChild(BRMenu, 1);

    auto refreshSpr = CCSprite::createWithSpriteFrameName("GJ_updateBtn_001.png");
    refreshSpr->setScale(0.75);
    m_refreshButton = CCMenuItemSpriteExtra::create(
        refreshSpr, this, menu_selector(BetterGauntletSelectLayer::onRefresh));
    m_refreshButton->setID("refresh-button");
    BRMenu->addChild(m_refreshButton);

    auto leaderboardSpr =
        CCSprite::createWithSpriteFrameName("GJ_levelLeaderboardBtn_001.png");
    leaderboardSpr->setScale(0.75);
    m_leaderboardButton = CCMenuItemSpriteExtra::create(
        leaderboardSpr, this,
        menu_selector(BetterGauntletSelectLayer::onLeaderboard));
    m_leaderboardButton->setID("leaderboard-button");
    BRMenu->addChild(m_leaderboardButton);

    BRMenu->updateLayout();

    // Top menu (title + toggle)
    auto topMenu = CCMenu::create();
    topMenu->setPosition({winSize.width / 2, director->getScreenTop() - 39});
    topMenu->setID("top-menu"_spr);
    this->addChild(topMenu, 1);

    m_vanillaTitle = CCSprite::create("GR_gauntletTitle_01_001.png"_spr);
    if (m_vanillaTitle) {
        m_vanillaTitle->setID("title"_spr);
        m_vanillaTitle->setAnchorPoint(ccp(0.5, 0.5));
        m_vanillaTitle->setZOrder(10);
        m_vanillaTitle->setScale(0.575);
        topMenu->addChild(m_vanillaTitle);
    }

    m_betterTitle = CCSprite::create("GR_gauntletTitle_02_001.png"_spr);

    m_absoluteGauntlets = CCMenuItemSpriteExtra::create(
        m_betterTitle,
        this,
        menu_selector(BetterGauntletSelectLayer::boom)
    );
    m_absoluteGauntlets->setID("better-title"_spr);
    m_absoluteGauntlets->setAnchorPoint(ccp(0.5, 0.5));
    m_absoluteGauntlets->setZOrder(10);
    m_absoluteGauntlets->setScale(0.575);
    m_absoluteGauntlets->setVisible(false);
    m_absoluteGauntlets->m_baseScale = 0.575;
    m_absoluteGauntlets->m_scaleMultiplier = 1.075;
    topMenu->addChild(m_absoluteGauntlets);

    if (auto GDX = Loader::get()->getLoadedMod("arcticwoof.gauntlets_deluxe")) {
        auto glm = GameLevelManager::get();
        auto previousDelegate = glm->m_levelManagerDelegate;

        if (auto vanillaLayer = GauntletSelectLayer::create(0)) {
            glm->m_levelManagerDelegate = previousDelegate;

            vanillaLayer->retain();
            this->runAction(CCSequence::create(
                CCDelayTime::create(0.f),
                CallFuncExt::create([this, vanillaLayer] {
                    auto gdxButton = vanillaLayer->getChildByIDRecursive("arcticwoof.gauntlets_deluxe/gauntlets-deluxe-button");
                    if (!gdxButton) {
                        gdxButton = vanillaLayer->getChildByIDRecursive("arcticwoof.gauntlets_deluxe/rated-layouts-gauntlets-button");
                    }

                    if (gdxButton) {
                        auto targetMenu = static_cast<CCMenu*>(this->getChildByID("top-right-menu"));
                        if (targetMenu) {
                            gdxButton->retain();
                            gdxButton->removeFromParentAndCleanup(false);
                            targetMenu->addChild(gdxButton);
                            targetMenu->updateLayout();
                            gdxButton->release();
                        }
                    } else {
                        log::warn("GauntletSelectLayer: Gauntlets Deluxe is loaded but its button wasn't found");
                    }

                    vanillaLayer->release();
                }),
                nullptr
            ));
        }
    }

    buildCustomListToggle(topMenu);
}

// Level loading delegates

void BetterGauntletSelectLayer::loadLevelsFinished(CCArray *levels, char const *key, int type) {
    auto glm = GameLevelManager::get();
    if (glm->m_levelManagerDelegate == this)
        glm->m_levelManagerDelegate = nullptr;

    if (m_loadingCircle) {
        m_loadingCircle->removeFromParent();
        m_loadingCircle = nullptr;
    }

    if (!levels || levels->count() == 0) {
        Notification::create("No gauntlets returned from server.", NotificationIcon::Error)->show();
        return;
    }

    m_gauntletPacks = levels;
    m_gauntletPacks->retain();

    buildGauntletNodes(levels);

    if (auto topMenu = static_cast<CCMenu*>(this->getChildByIDRecursive("top-menu"_spr))) {
        buildCustomListToggle(topMenu);
    }
    }

    void BetterGauntletSelectLayer::loadLevelsFailed(char const *key, int type) {
    auto glm = GameLevelManager::get();
    if (glm->m_levelManagerDelegate == this) glm->m_levelManagerDelegate = nullptr;

    if (m_loadingCircle) {
        m_loadingCircle->removeFromParent();
        m_loadingCircle = nullptr;
    }

    Notification::create("Gauntlets failed to load", NotificationIcon::Error, 1.5)->show();
    }

    // Build gauntlet nodes from server data

    void BetterGauntletSelectLayer::buildGauntletNodes(CCArray *gauntlets) {
    auto allGauntlets = CCArray::create();
    allGauntlets->addObjectsFromArray(gauntlets);
    UnreleasedGauntlets::appendMissingGauntlets(allGauntlets);

    std::vector<GJMapPack *> packs;
    auto gm = GameManager::sharedState();
    for (auto *obj : CCArrayExt<GJMapPack *>(allGauntlets)) {

        if (static_cast<GauntletType>(obj->m_packID) == GauntletType::Chaos &&
            !gm->getUGV("19")) continue;

        packs.push_back(obj);
    }
    std::sort(packs.begin(), packs.end(), [](GJMapPack *a, GJMapPack *b) {
        return a->m_packID < b->m_packID;
    });

    setupScrollMode();

    if (!m_gauntletBtnContainer)
        return;

    for (auto *pack : packs) {
        auto gauntletNode = GauntletNode::create(pack);
        if (!gauntletNode) continue;

        for (auto *child : CCArrayExt<CCNode *>(gauntletNode->getChildren())) {
            if (auto menu = typeinfo_cast<CCMenu *>(child)) {
                menu->setEnabled(false);
                menu->setTouchEnabled(false);
            }
        }

        auto btn = CCMenuItemSpriteExtra::create(
            gauntletNode,
            this,
            menu_selector(BetterGauntletSelectLayer::onPlay)
        );
        btn->setUserObject(pack);
        btn->setTag(pack->m_packID);
        btn->setContentSize({110, 220});
        btn->m_scaleMultiplier = 1.05;
        gauntletNode->setPosition(btn->getContentSize() / 2);

        if (UnreleasedGauntlets::isUnreleased(static_cast<GauntletType>(pack->m_packID))) {
            btn->setEnabled(false);

            if (auto pop = CCSprite::createWithSpriteFrameName("GR_errorPop_02_001.png"_spr)) {
                pop->setID("unreleased-pop"_spr);
                pop->setPosition({btn->getContentWidth() / 2, 83});
                pop->setScale(0.75);
                btn->addChild(pop, 10);
            }
        }

        m_gauntletBtnContainer->addChild(btn);
    }

    if (m_gauntletBtnContainer->getChildrenCount() < 5) {
        m_gauntletBtnContainer->setAnchorPoint({0.0, 0.5});
        m_gauntletBtnContainer->setPositionX(58.5);
    } else {
        m_gauntletBtnContainer->setAnchorPoint({0, 0.5});
        m_gauntletBtnContainer->setPositionX(0);
    }

    m_gauntletBtnContainer->updateLayout();

    m_customScrollLayer->getContentLayer()->setContentWidth(m_gauntletBtnContainer->getContentWidth());

    styleGauntletButtons();
    applyEdgeFade(m_gauntletBtnContainer);
    loadScrollPos();

    if (m_showCustomList) {
        toggleList(nullptr);
    }
}

void BetterGauntletSelectLayer::setupScrollMode() {
    CCDirector *director = CCDirector::sharedDirector();
    CCSize winSize = director->getWinSize();

    if (m_customScrollLayer && m_customScrollLayer->getParent())
        return;

    // Clean up if re-entering
    if (m_customScrollLayer) {
        m_customScrollLayer->removeFromParent();
        m_customScrollLayer = nullptr;
    }
    if (m_customScrollBar) {
        m_customScrollBar->removeFromParent();
        m_customScrollBar = nullptr;
    }
    if (m_gauntletBtnContainer) {
        m_gauntletBtnContainer->removeFromParent();
        m_gauntletBtnContainer = nullptr;
    }

    m_gauntletBtnContainer = CCMenu::create();
    m_gauntletBtnContainer->setAnchorPoint({0, 0.5});
    m_gauntletBtnContainer->setID("gauntlet-btns");
    m_gauntletBtnContainer->setLayout(RowLayout::create()
        ->setAxisReverse(false)
        ->setAxisAlignment(AxisAlignment::Start)
        ->setGap(3)
        ->setAutoGrowAxis(true)
        ->setPadding({60, 0, 60, 0})
    );

    m_customScrollLayer = alpha::ui::AdvancedScrollLayer::create(m_gauntletBtnContainer->getContentSize());
    m_customScrollLayer->setHorizontalScroll(true);
    m_customScrollLayer->setVerticalScroll(false);
    m_customScrollLayer->setPosition(winSize.width / 2, winSize.height / 2 - 19);
    m_customScrollLayer->setContentWidth(winSize.width);
    m_customScrollLayer->setID("gauntlet-buttons"_spr);
    m_customScrollLayer->ignoreAnchorPointForPosition(false);
    this->addChild(m_customScrollLayer);

    m_customScrollBar = alpha::ui::AdvancedScrollBar::create(m_customScrollLayer, alpha::ui::ScrollOrientation::HORIZONTAL);
    m_customScrollBar->setPosition({winSize.width / 2, m_customScrollLayer->getPositionY() - 126});
    m_customScrollBar->setContentSize({12, winSize.height + 125});
    m_customScrollBar->setID("gauntlet-scrollbar"_spr);
    this->addChild(m_customScrollBar);

    m_customScrollLayer->getContentLayer()->addChild(m_gauntletBtnContainer);

    m_sliderLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_sliderLabel->setScale(0.5f);
    m_sliderLabel->setPosition(
        {winSize.width / 2, director->getScreenBottom() + 6.5f});
    this->addChild(m_sliderLabel);
}

void BetterGauntletSelectLayer::styleGauntletButtons() {
    auto scrollLayer = m_customScrollLayer;
    if (!scrollLayer) return;
    auto btnNode = scrollLayer->getContentLayer()->getChildByID("gauntlet-btns");
    if (!btnNode) return;
    auto btnContainer = btnNode->getChildren();
    if (!btnContainer) return;

    for (auto obj : CCArrayExt(btnContainer)) {
        auto gauntletBtn = typeinfo_cast<CCMenuItemSpriteExtra *>(obj);
        if (!gauntletBtn) continue;

        auto oldBg = static_cast<NineSlice*>(gauntletBtn->getChildByIDRecursive("background"));
        if (oldBg) {
            auto bgNode = NineSlice::create("GR_squareB_01.png"_spr);
            bgNode->setID("background");
            bgNode->setContentSize({110, 220});
            bgNode->setPosition(oldBg->getPosition());
            bgNode->setAnchorPoint(oldBg->getAnchorPoint());
            bgNode->setColor(oldBg->getColor());
            oldBg->getParent()->addChild(bgNode, oldBg->getZOrder());
            oldBg->removeFromParent();
        }

        auto infoNode = gauntletBtn->getChildByIDRecursive("gauntlet-info-node");
        if (infoNode) infoNode->setPositionY(-2.5);

        auto nameLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("gauntlet-name-label"));
        if (nameLabel) nameLabel->setPositionY(84);

        auto gauntletLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("gauntlet-label"));
        if (gauntletLabel && nameLabel) gauntletLabel->setPositionY(nameLabel->getPositionY() - 15);

        auto nameShadowLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("gauntlet-name-shadow-label"));
        if (nameShadowLabel && nameLabel) nameShadowLabel->setPosition(ccp(nameLabel->getPositionX() + 2, nameLabel->getPositionY() - 2));

        auto gauntletShadowLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("gauntlet-shadow-label"));
        if (gauntletShadowLabel && gauntletLabel) gauntletShadowLabel->setPosition(ccp(gauntletLabel->getPositionX() + 2, gauntletLabel->getPositionY() - 2));

        auto chestSpr = static_cast<CCSprite *>(
            gauntletBtn->getChildByIDRecursive("chest-sprite"));

        auto chestShadowSpr = static_cast<CCSprite *>(
            gauntletBtn->getChildByIDRecursive("chest-shadow-sprite"));
        if (chestSpr && chestShadowSpr) {
            chestSpr->setPositionY(-64.5);
            chestSpr->setScale(0.3);
            chestShadowSpr->setPosition(ccp(chestSpr->getPositionX() + 2, chestSpr->getPositionY() - 2));
            chestShadowSpr->setScale(0.3);
        }

        auto rewardLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("reward-label"));

        auto rewardShadowLabel = static_cast<CCLabelBMFont *>(
            gauntletBtn->getChildByIDRecursive("reward-shadow-label"));
        if (rewardLabel && rewardShadowLabel && chestSpr) {
            rewardLabel->setPositionY(chestSpr->getPositionY() - 13.5);
            rewardLabel->setScale(0.5);
            rewardLabel->setZOrder(3);
            rewardShadowLabel->setPosition(ccp(rewardLabel->getPositionX() + 2, rewardLabel->getPositionY() - 2));
            rewardShadowLabel->setScale(0.5);
        }

        auto pack = static_cast<GJMapPack *>(gauntletBtn->getUserObject());
        std::string gauntletName = "unknown";
        if (pack) {
        gauntletName =
            GauntletNode::nameForType(static_cast<GauntletType>(pack->m_packID));
        std::transform(gauntletName.begin(), gauntletName.end(),
                        gauntletName.begin(), [](unsigned char c) {
                        return c == ' ' ? '-' : static_cast<char>(std::tolower(c));
                        });
        }

        gauntletBtn->setID(fmt::format("gauntlet-button-{}", gauntletName));
    }
}

// Scroll position

void BetterGauntletSelectLayer::saveScrollPos() {
    if (m_customScrollLayer) {
        float max = m_customScrollLayer->getHorizontalMax();
        if (max > 0) m_scrollLocation = m_customScrollLayer->getScrollPoint().x;
    }
}

void BetterGauntletSelectLayer::loadScrollPos() {
    if (m_scrollLocation > 0 && m_customScrollLayer) {
        m_customScrollLayer->setScrollX(m_scrollLocation, false);
    }

    if (Mod::get()->getSettingValue<bool>("advscroll-pos-label") &&
        m_sliderLabel && m_customScrollLayer) {
        m_sliderLabel->setString(fmt::format("{:.4f} / {:.4f}", m_scrollLocation, m_customScrollLayer->getHorizontalMax()).c_str());
    }
}

// Callbacks

void BetterGauntletSelectLayer::onEnterTransitionDidFinish() {
    CCLayer::onEnterTransitionDidFinish();
    m_exiting = false;
}

void BetterGauntletSelectLayer::onPlay(CCObject *sender) {
    if (m_exiting || m_playBlocked)
        return;
    GameManager *gm = GameManager::sharedState();

    auto btn = static_cast<CCMenuItemSpriteExtra *>(sender);
    auto pack = static_cast<GJMapPack *>(btn->getUserObject());
    if (!pack)
        return;

    GauntletType type = static_cast<GauntletType>(pack->m_packID);

    if (type == GauntletType::Chaos) m_locked = !gm->getUGV("19"); // Spoken to Demon Guardian
    else if (type == GauntletType::Demon) m_locked = !gm->getUGV("13"); // Demon Guardian freed
    else m_locked = false;

    if (m_locked) {
        m_playBlocked = true;

        if (type == GauntletType::Demon) {
            std::vector<DialogObject*> demonDialog = {
            DialogObject::create(
                "...",
                "It's no use, that <cg>Gauntlet</c> is <cl>locked</c>.",
                2,
                1,
                false,
                ccWHITE
            ),
            DialogObject::create(
                "...",
                "The <co>Demon Guardian</c> was the only one who could open it.",
                2,
                0.9,
                false,
                ccWHITE
            ),
            DialogObject::create(
                "...",
                "Not sure what happened to him. He always was a bit crazy.",
                2,
                1.1,
                false,
                ccWHITE
            ),
        };

        auto dialogArray = CCArray::create();
        for (auto dialog : demonDialog) dialogArray->addObject(dialog);

        auto dialog = DialogLayer::createDialogLayer(demonDialog[0], dialogArray, 2);
        dialog->m_delegate = this;
        dialog->addToMainScene();
        dialog->animateInRandomSide();
        }

        unblockPlay();

        return;
    }
    
    m_exiting = true;
    saveScrollPos();

    auto scene = BetterGauntletLayer::scene(type);
    if (scene) {
        if (CCScene::get()->getUserFlag("from-redash"_spr)) {
            scene->setUserFlag("from-redash"_spr, true);
            CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.5f, scene));
        } else {
            CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.5f, scene));
        }
    }
    else m_exiting = false;
}

void BetterGauntletSelectLayer::unblockPlay() { 
    m_playBlocked = false;
}

void BetterGauntletSelectLayer::boom(CCObject *sender) {
    auto sfx = FMODAudioEngine::get()->playEffect("vine-boom.mp3"_spr);

    auto winSize = CCDirector::get()->getWinSize();
    auto absGauntSpr = CCSprite::create("absolutegauntlets.png"_spr);
    absGauntSpr->setPosition(winSize / 2);
    absGauntSpr->setScaleX(winSize.width / absGauntSpr->getContentWidth());
    absGauntSpr->setScaleY(winSize.height / absGauntSpr->getContentHeight());
    addChild(absGauntSpr, 9999);

    absGauntSpr->runAction(CCSequence::create(
        CCDelayTime::create(0.25),
        CCFadeTo::create(1.15, 0),
        CallFuncExt::create([absGauntSpr] { absGauntSpr->removeFromParent(); }),
        nullptr
    ));
}

void BetterGauntletSelectLayer::keyBackClicked() {
    onBack(nullptr);
}

void BetterGauntletSelectLayer::onBack(CCObject *sender) {
    if (m_exiting) return;
    m_exiting = true;
    m_scrollLocation = 0;
    m_showCustomList = false;

    if (CCScene::get()->getUserFlag("from-redash"_spr)) {
        CCDirector::get()->popSceneWithTransition(0.5f, kPopTransitionFade);
        return;
    }

    auto scene = CreatorLayer::scene();
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.5f, scene));
}

void BetterGauntletSelectLayer::onRefresh(CCObject *sender) {
    if (m_showingCustomList) {
        if (m_customGauntletScrollLayer) {
            m_customGauntletScrollLayer->removeFromParent();
            m_customGauntletScrollLayer = nullptr;
        }
        if (m_customGauntletScrollBar) {
            m_customGauntletScrollBar->removeFromParent();
            m_customGauntletScrollBar = nullptr;
        }
        if (m_customListLoadingCircle) {
            m_customListLoadingCircle->removeFromParent();
            m_customListLoadingCircle = nullptr;
        }

        CustomGauntletManager::get()->clearCache();
        buildCustomList();
    } else {
        saveScrollPos();

        if (m_sliderLabel) {
        m_sliderLabel->removeFromParent();
        m_sliderLabel = nullptr;
        }
        if (m_customScrollLayer) {
        m_customScrollLayer->removeFromParent();
        m_customScrollLayer = nullptr;
        }
        if (m_customScrollBar) {
        m_customScrollBar->removeFromParent();
        m_customScrollBar = nullptr;
        }
        if (m_gauntletBtnContainer) {
        m_gauntletBtnContainer->removeFromParent();
        m_gauntletBtnContainer = nullptr;
        }
        if (m_gauntletPacks) {
        m_gauntletPacks->release();
        m_gauntletPacks = nullptr;
        }

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto spinner = CCSprite::create("loadingCircle.png");
        spinner->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        spinner->runAction(
            CCRepeatForever::create(CCRotateBy::create(1.0f, 360.0f)));
        spinner->setPosition(winSize / 2);
        spinner->setID("loading-circle");
        m_loadingCircle = spinner;
        this->addChild(m_loadingCircle, 10);

        GameLevelManager::get()->m_levelManagerDelegate = this;
        GameLevelManager::get()->getGauntlets();
    }
}

void BetterGauntletSelectLayer::onNewInfo(CCObject *sender) {
    std::vector<GauntletInfoPopup::InfoPage> pages = {
        {
            "The Lost Gauntlets",
            "<cy>The Lost Gauntlets</c> are a series of themed collections "
            "of five (5) rated levels that grant a <cg>special reward</c> upon "
            "completion. "
            "They are made by <co>RobTop</c> based on which levels fit the theme, "
            "or are placed "
            "in by official <cj>Creator Contests</c>. Make sure to check in "
            "regularly for new "
            "Gauntlet Creator Contests on <co>RobTop's</c> <cr>social medias</c>!"
        },
        {
            "The Forgotten Gauntlets",
            "<cy>The Forgotten Gauntlets</c> list is a collection made up of "
            "<cl>custom Gauntlets</c>. "
            "These Gauntlets are collections of five (5) rated levels which grant a "
            "<cg>custom reward</c> once "
            "completed. These Gauntlets are made by <cc>Better Gauntlets'</c> <co>Gauntlet Managers</c>. "
            "The Forgotten Gauntlets is a way for the community to band together and create  "
            "their own Gauntlets, or for Gauntlet Managers to create their own Gauntlets for the community to enjoy. "
            "The Gauntlets may be placed in via Creator Contests, Special Events, or via the "
            "<cc>Better Gauntlets</c> Discord server. "
        }
    };

    GauntletInfoPopup::create(pages)->show();
}

void BetterGauntletSelectLayer::onDiscord(CCObject *sender) {
    createQuickPopup(
        "Join the Community",
        "Come join the community Discord and talk about current and upcoming "
        "<cc>Gauntlets</c>, stuff about <cg>Geometry Dash</c>, or <cy>anything "
        "at all</c>!\n\nWe'd be happy to have you!",
        "Decline", "Accept", [](FLAlertLayer *, bool accepted) {
            if (accepted)
            web::openLinkInBrowser("https://discord.gg/fuz6JDpncq");
        });
    }

void BetterGauntletSelectLayer::onLeaderboard(CCObject *sender) {
    LeaderboardPopup::create()->show();
}

void BetterGauntletSelectLayer::onKofi(CCObject* sender) {
    log::info("hey jay");
}

    // Custom gauntlets toggle

void BetterGauntletSelectLayer::toggleList(CCObject *sender) {
    m_showingCustomList = !m_showingCustomList;
    m_showCustomList = m_showingCustomList;

    if (m_customScrollLayer) m_customScrollLayer->setVisible(!m_showingCustomList);
    if (m_customScrollBar) m_customScrollBar->setVisible(!m_showingCustomList);
    if (m_vanillaTitle) m_vanillaTitle->setVisible(!m_showingCustomList);
    if (m_absoluteGauntlets) m_absoluteGauntlets->setVisible(m_showingCustomList);
    if (m_customGauntletScrollLayer) m_customGauntletScrollLayer->setVisible(m_showingCustomList);
    if (m_customGauntletScrollBar) m_customGauntletScrollBar->setVisible(m_showingCustomList);
    if (m_customListLoadingCircle) m_customListLoadingCircle->setVisible(m_showingCustomList);

    buildCustomList();
}

void BetterGauntletSelectLayer::buildCustomList() {
    if (m_customGauntletScrollLayer || m_customListLoadingCircle)
        return;

    auto winSize = CCDirector::sharedDirector()->getWinSize();

    if (CustomGauntletManager::get()->hasCached()) {
        populateCustomList(CustomGauntletManager::get()->getCached());
        return;
    }

    auto loadingCircle = CCSprite::create("loadingCircle.png");
    loadingCircle->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
    loadingCircle->runAction(CCRepeatForever::create(
        CCRotateBy::create(1.0f, 360.0f)
    ));
    loadingCircle->setID("custom-list-loading"_spr);
    loadingCircle->setPosition(winSize / 2);
    loadingCircle->setVisible(m_showingCustomList);
    this->addChild(loadingCircle, 10);
    m_customListLoadingCircle = loadingCircle;

    Ref<BetterGauntletSelectLayer> self(this);
    CustomGauntletManager::get()->whenReady([self](bool ok, int code) {
        if (!self->getParent()) return; // layer already closed

        if (self->m_customListLoadingCircle) {
            self->m_customListLoadingCircle->removeFromParent();
            self->m_customListLoadingCircle = nullptr;
        }

        if (!ok) {
            if (self->m_showingCustomList) {
                Notification::create(
                    fmt::format("Failed to load custom gauntlets: HTTP {}", code),
                    NotificationIcon::Error, 2)
                    ->show();
                self->m_showingCustomList = false;
                m_showCustomList = false;
                if (self->m_customScrollLayer) self->m_customScrollLayer->setVisible(true);
                if (self->m_customScrollBar) self->m_customScrollBar->setVisible(true);
                if (self->m_vanillaTitle) self->m_vanillaTitle->setVisible(true);
                if (self->m_absoluteGauntlets) self->m_absoluteGauntlets->setVisible(false);
            }
            return;
        }

        auto const& gauntlets = CustomGauntletManager::get()->getCached();
        if (gauntlets.empty()) {
            if (self->m_showingCustomList) {
                Notification::create("There are no Gauntlets yet!",
                                    NotificationIcon::Warning, 2)
                    ->show();
            }
            return;
        }

        self->populateCustomList(gauntlets);
    });
}

void BetterGauntletSelectLayer::applyEdgeFade(CCNode* listContent) {
    if (!listContent) return;

    if (!m_fadeCreated) {
        m_fadeCreated = true;
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        constexpr float FadeWidth = 50.f;
        m_fadeTextured = createFade(true, 12.5, winSize.width, FadeWidth, winSize.width + 12.5);
        m_fadeColored = createFade(false, 12.5, winSize.width, FadeWidth, winSize.width + 12.5);
    }
    // if a shader failed, applyFade leaves those nodes on their normal shader
    applyFade(listContent, m_fadeTextured, m_fadeColored);
}

void BetterGauntletSelectLayer::populateCustomList(std::vector<CustomGauntletData> const &gauntlets) {
    auto winSize = CCDirector::sharedDirector()->getWinSize();

    auto container = CCMenu::create();
    container->setLayout(RowLayout::create()
        ->setAxisAlignment(AxisAlignment::Start)
        ->setGap(3)
        ->setAutoGrowAxis(true)
        ->setPadding({60, 0, 60, 0}));
    container->setPositionY(117);
    container->setID("custom-gauntlet-btns"_spr);

    for (auto const &data : gauntlets) {
        auto node =
            CustomGauntletNode::create(data, [](CustomGauntletData const &tapped) {
            auto sc = CustomGauntletLayer::scene(tapped);
            if (!sc) return;
            if (CCScene::get()->getUserFlag("from-redash"_spr)) {
                sc->setUserFlag("from-redash"_spr, true);
                CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.5f, sc));
            } else {
                CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.5f, sc));
            }
        });
        if (!node) continue;

        if (data.featured) {
            auto glow = NineSlice::create("GR_featureGlow_001.png"_spr);
            glow->setContentSize({85, 160});
            glow->setScale(1.475);
            glow->setColor({255, 200, 67});
            glow->setPosition(node->getContentSize() / 2);
            glow->setID("feature-glow"_spr);
            node->addChild(glow, -1);

            auto stars = GameToolbox::particleFromString(
                "8a-1a1.75a0.25a4a90a180a0a20a45a100a0a0a0a0a0a0a50a0a90a53a0."
                "964706a0a0.847059a0a0.329412a0a0.5a0a10a0a90a53a0.321569a0a0."
                "192157a0a0a0a0.25a0a0.35a0a1a0a0a0a0a0a0a0a0a2a1a0a0a0a169a0a0a0."
                "5a0a0a0a0a0a0a0a0a0a0a0",
                NULL, false);
            stars->setPosition(node->getContentSize() / 2);
            stars->setID("stars");
            node->addChild(stars, 1);
        }

        container->addChild(node);
    }

    if (container->getChildrenCount() < 5)
        container->setAnchorPoint({0.5, 0.5});
    else {
        container->setAnchorPoint({0, 0.5});
        container->setPositionX(0);
    }

    container->updateLayout();
    applyEdgeFade(container);

    auto scrollLayer = alpha::ui::AdvancedScrollLayer::create(container->getContentSize());
    scrollLayer->setHorizontalScroll(true);
    scrollLayer->setVerticalScroll(false);
    scrollLayer->setPosition(winSize.width / 2, winSize.height / 2 - 19);
    scrollLayer->setContentWidth(winSize.width);
    scrollLayer->setID("custom-gauntlet-scroll"_spr);
    scrollLayer->ignoreAnchorPointForPosition(false);
    scrollLayer->setVisible(m_showingCustomList);
    this->addChild(scrollLayer);
    m_customGauntletScrollLayer = scrollLayer;

    scrollLayer->getContentLayer()->addChild(container);
    scrollLayer->getContentLayer()->setContentWidth(container->getContentWidth());

    if (container->getChildrenCount() > 4) {
        auto scrollBar = alpha::ui::AdvancedScrollBar::create(
            scrollLayer,
            alpha::ui::ScrollOrientation::HORIZONTAL
        );
        scrollBar->setPosition({winSize.width / 2, scrollLayer->getPositionY() - 126});
        scrollBar->setContentSize({12, winSize.height + 125});
        scrollBar->setID("custom-gauntlet-bar"_spr);
        scrollBar->setVisible(m_showingCustomList);
        this->addChild(scrollBar, 1);
        m_customGauntletScrollBar = scrollBar;
    }

    // TEMP [FeaturedDebug]: remove once the featured visuals issue is found
    {
        int featuredCount = 0;
        for (auto const& d : gauntlets) if (d.featured) featuredCount++;
        log::info("[FeaturedDebug] populateCustomList: {} gauntlets, {} featured", gauntlets.size(), featuredCount);
        for (auto const& d : gauntlets)
            log::info("[FeaturedDebug]   id={} name='{}' featured={}", d.id, d.name, d.featured);
    }
    Ref<CCMenu> dbgContainer = container;
    this->runAction(CCSequence::create(
        CCDelayTime::create(1.0f),
        CallFuncExt::create([dbgContainer] {
            auto describe = [](char const* what, CCNode* n) {
                if (!n) {
                    log::info("[FeaturedDebug]     {}: MISSING", what);
                    return;
                }
                auto world = n->convertToWorldSpace({0, 0});
                bool chainVisible = true;
                for (auto p = n; p; p = p->getParent()) if (!p->isVisible()) chainVisible = false;
                GLubyte opacity = 255;
                if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(n)) opacity = rgba->getDisplayedOpacity();
                log::info(
                    "[FeaturedDebug]     {}: visible={} chainVisible={} z={} size=({}, {}) scale={} opacity={} world=({}, {}) parent={}",
                    what, n->isVisible(), chainVisible, n->getZOrder(),
                    n->getContentWidth(), n->getContentHeight(), n->getScale(), (int)opacity,
                    world.x, world.y, n->getParent() ? std::string(n->getParent()->getID()) : std::string("<none>")
                );
            };
            log::info("[FeaturedDebug] container children={} running={}", dbgContainer->getChildrenCount(), dbgContainer->isRunning());
            for (auto node : CCArrayExt<CCNode*>(dbgContainer->getChildren())) {
                auto glow = node->getChildByID("feature-glow"_spr);
                auto stars = node->getChildByID("stars");
                auto shine = node->getChildByIDRecursive("shine");
                if (!glow && !stars && !shine) continue;
                log::info("[FeaturedDebug]   node '{}' ({}) children={}", node->getID(), typeid(*node).name(), node->getChildrenCount());
                describe("node", node);
                describe("feature-glow", glow);
                describe("stars", stars);
                if (auto ps = typeinfo_cast<CCParticleSystem*>(stars))
                    log::info("[FeaturedDebug]       stars particles={} active={}", ps->getParticleCount(), ps->isActive());
                describe("shine", shine);
                if (auto ps = typeinfo_cast<CCParticleSystem*>(shine))
                    log::info("[FeaturedDebug]       shine particles={} active={}", ps->getParticleCount(), ps->isActive());
            }
        }),
        nullptr
    ));
}

constexpr int RequiredGauntletCount = 10;

int BetterGauntletSelectLayer::completedGauntlets() {
    if (!m_gauntletPacks) return 0;

    auto gsm = GameStatsManager::sharedState();
    int completed = 0;
    for (auto* pack : CCArrayExt<GJMapPack*>(m_gauntletPacks)) {
        if (gsm->isGauntletChestUnlocked(pack->m_packID)) completed++;
    }
    return completed;
}

bool BetterGauntletSelectLayer::isCustomListUnlocked() {
    return completedGauntlets() >= RequiredGauntletCount;
}

void BetterGauntletSelectLayer::buildCustomListToggle(CCMenu *topMenu) {
    if (auto existing = topMenu->getChildByID("toggle-list-button"))
        existing->removeFromParent();

    auto toggleOff = CCSpriteGrayscale::create("GR_gauntletStar_001.png"_spr);
    toggleOff->setOpacity(80);
    toggleOff->setColor(ccc3(128, 128, 128));

    if (!isCustomListUnlocked()) {
        auto lockedBtn = CCMenuItemSpriteExtra::create(
            toggleOff,
            this,
            menu_selector(BetterGauntletSelectLayer::onLockedListToggle)
        );
        lockedBtn->setID("toggle-list-button");
        lockedBtn->setPosition({102, 17.5});
        lockedBtn->setScale(0.65);
        lockedBtn->setOpacity(80);
        lockedBtn->m_baseScale = 0.65f;
        topMenu->addChild(lockedBtn);

        auto lockSpr = CCSprite::createWithSpriteFrameName("gauntletLock_001.png");
        lockSpr->setID("custom-list-lock"_spr);
        lockSpr->setPosition({18, 26});
        lockSpr->setZOrder(5);
        lockedBtn->addChild(lockSpr);
        lockedBtn->m_baseScale = 0.65f;
        return;
    }

    auto toggleOn = CCSprite::create("GR_gauntletStar_001.png"_spr);
    auto toggleBtn = CCMenuItemToggler::create(
        toggleOff,
        toggleOn,
        this,
        menu_selector(BetterGauntletSelectLayer::toggleList)
    );
    toggleBtn->setID("toggle-list-button");
    toggleBtn->setPosition({102, 17.5});
    toggleBtn->setScale(0.65);
    toggleBtn->setOpacity(80);
    toggleBtn->toggle(m_showingCustomList);
    topMenu->addChild(toggleBtn);
}

void BetterGauntletSelectLayer::checkManagerStatus() {
    auto accountID = GJAccountManager::get()->m_accountID;
    Ref<BetterGauntletSelectLayer> self(this);
    GauntletManagerCache::get()->isManager(accountID, [self](bool isManager) {
        if (!isManager) return;
        if (self->m_managerButton) return;

        auto TRMenu = self->getChildByIDRecursive("top-right-menu");
        if (!TRMenu) return;

        auto managerBtnSpr = CircleButtonSprite::createWithSprite(
            "GR_gauntletStar_001.png"_spr,
            1,
            CircleBaseColor::DarkPurple,
            CircleBaseSize::Medium
        );
        managerBtnSpr->setScale(0.75);

        auto manageBtn = CCMenuItemExt::createSpriteExtra(
            managerBtnSpr,
            [](CCMenuItemSpriteExtra *) {GauntletManagerPopup::create()->show();});
        manageBtn->setID("manager-button"_spr);
        self->m_managerButton = manageBtn;
        TRMenu->addChild(manageBtn);
        TRMenu->updateLayout();
    });
}

void BetterGauntletSelectLayer::onLockedListToggle(CCObject *sender) {

    if (m_dialogIndex == 0) {
    std::vector<DialogObject *> GK_Dialog = {
        DialogObject::create(
            "The Gauntlet Keeper",
            "A newcomer...",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "You should not be here. This is a place for the <cy>worthy</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Only those who have <co>overcome the challenges</c> may enter.",
            1,
            0.85,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "<cr>You have not yet proven yourself to be worthy</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Do not bother me again. Next time we meet, I will not be so<d045>.<d045>.<d045>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "<cy>Forgiving</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
    };

    auto dialogArray = CCArray::create();
    for (auto dialog : GK_Dialog) {
        dialogArray->addObject(dialog);
    }

    if (GK_Dialog[0]) {
        DialogIcon::setDialogSequenceCustomIcons(
            GK_Dialog, {
            "GKDialog_1.png"_spr,
            "GKDialog_2.png"_spr,
            "GKDialog_2.png"_spr,
            "GKDialog_11.png"_spr,
            "GKDialog_1.png"_spr,
            "GKDialog_11.png"_spr
        });
        auto dialog = DialogLayer::createDialogLayer(GK_Dialog[0], dialogArray, 5);
        static_cast<NineSlice*>(dialog->m_mainLayer->getChildByIndex(0))->setColor({128, 128, 128});
        dialog->addToMainScene();
        dialog->animateInRandomSide();
        }
    }

    if (m_dialogIndex == 1) {
    std::vector<DialogObject *> GK_Dialog = {
        DialogObject::create(
            "The Gauntlet Keeper",
            "Have you not understood my words? <d050>These <cy>Gauntlets</c> are for the <co>worthy</c>, <d045>the <co>skilled</c>.",
            1,
            0.85,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Those who are declared <co>conquerer</c> may step foot...",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "...or <d025>slide...",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "...Into these <cy>forgotten halls</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "You must be an eager adventurer...",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "An <cr>annoying</c> one at that.",
            1,
            0.67,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Now leave me be. <d040>I have <cy>important matters to attend to</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "<cr>Do not anger me</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
    };

    auto dialogArray = CCArray::create();
    for (auto dialog : GK_Dialog) dialogArray->addObject(dialog);

    if (GK_Dialog[0]) {
        DialogIcon::setDialogSequenceCustomIcons(
            GK_Dialog, {
            "GKDialog_1.png"_spr,
            "GKDialog_1.png"_spr,
            "GKDialog_5.png"_spr,
            "GKDialog_3.png"_spr,
            "GKDialog_3.png"_spr,
            "GKDialog_10.png"_spr,
            "GKDialog_2.png"_spr,
            "GKDialog_11.png"_spr
        });
        auto dialog = DialogLayer::createDialogLayer(GK_Dialog[0], dialogArray, 5);
        static_cast<NineSlice*>(dialog->m_mainLayer->getChildByIndex(0))->setColor({128, 128, 128});
        dialog->addToMainScene();
        dialog->animateInRandomSide();
        }
    }

    auto reaction = "";

    switch (int(completedGauntlets())) {
        case 0: reaction = "You aren't even trying."; break;
        case 1: reaction = "A noble start<d025>.<d025>.<d025>. But <cr>not even close</c>."; break;
        case 2: reaction = "Nice try, but <cy>nothing to show</c> for it."; break;
        case 3: reaction = "You're getting there, but not quite yet."; break;
        case 4: reaction = "Keep going, you're on the right track."; break;
        case 5: reaction = "Not bad, but there's room for improvement."; break;
        case 6: reaction = "Quick progress, <cj>respectable</c>."; break;
        case 7: reaction = "Nearly there, I see."; break;
        case 8: reaction = "<cy>Impressive</c>. Few remain for you."; break;
        case 9: reaction = "I see I have given you a simple challenge, <cg>well done</c>."; break;
    }

    if (m_dialogIndex == 2) {
    std::vector<DialogObject *> GK_Dialog = {
        DialogObject::create(
            "The Gauntlet Keeper",
            "I have told you this before, <d045>but you do not listen.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "<cy>You</c>. <d045><cy>are</c>. <d045><cy>not</c>. <d045><cy>worthy</c>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "I shall tell you this, <d045>however.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Conquer <cr>10 Gauntlets</c>, and I shall give you passage to the <cy>Forgotten Gauntlets</c>.",
            1,
            0.85,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            fmt::format("You have beaten <cy>{}</c>. <d050>{}.", completedGauntlets(), reaction).c_str(),
            1,
            0.85,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Prove to me that you are a true Gauntlet conquerer.",
            1,
            0.85,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "Now, with that being said<d015>.<d015>.<d015>.",
            1,
            1,
            false,
            ccWHITE
        ),
        DialogObject::create(
            "The Gauntlet Keeper",
            "<s260><cr>BEGONE</c></s>!",
            1,
            2,
            true,
            ccWHITE
        ),
    };

    auto dialogArray = CCArray::create();
    for (auto dialog : GK_Dialog) {
        dialogArray->addObject(dialog);
    }

    if (GK_Dialog[0]) {
        DialogIcon::setDialogSequenceCustomIcons(
            GK_Dialog, {
            "GKDialog_7.png"_spr,
            "GKDialog_11.png"_spr,
            "GKDialog_9.png"_spr,
            "GKDialog_7.png"_spr,
            "GKDialog_7.png"_spr,
            "GKDialog_7.png"_spr,
            "GKDialog_9.png"_spr,
            "GKDialog_12.png"_spr
        });
        auto dialog = DialogLayer::createDialogLayer(GK_Dialog[0], dialogArray, 5);
        static_cast<NineSlice*>(dialog->m_mainLayer->getChildByIndex(0))->setColor({128, 128, 128});
        m_dialogExitsToCreator = true;
        dialog->m_delegate = this;
        dialog->addToMainScene();
        dialog->animateInRandomSide();
        }
    }

    m_dialogIndex++;
}

void BetterGauntletSelectLayer::dialogClosed(DialogLayer *layer) {
    unblockPlay();

    if (!m_dialogExitsToCreator) return;
    m_dialogExitsToCreator = false;

    auto winSize = CCDirector::sharedDirector()->getWinSize();

    auto blackOut = CCLayerColor::create(ccc4(0, 0, 0, 255));
    blackOut->setContentSize(winSize);
    blackOut->setID("gauntlet-keeper-transition-blackout"_spr);
    CCDirector::sharedDirector()->getRunningScene()->addChild(blackOut, 1000);

    auto FMOD = FMODAudioEngine::get();
    auto sfx = FMOD->playEffect("GR_doorSlam_sfx.mp3"_spr);
    FMOD->setChannelVolume(sfx, AudioTargetType::SFXChannel, FMOD->m_sfxVolume);

    this->runAction(CCSequence::create(
        CCDelayTime::create(0.5f),
        CallFuncExt::create([] {
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto scene = CreatorLayer::scene();

        auto blackIn = CCLayerColor::create(ccc4(0, 0, 0, 255));
        blackIn->setContentSize(winSize);
        scene->addChild(blackIn, 1000);
        
        CCDirector::sharedDirector()->replaceScene(scene);

        blackIn->runAction(CCSequence::create(
            CCFadeOut::create(0.5f),
            CallFuncExt::create([blackIn] { blackIn->removeFromParent(); }),
            nullptr));
        }),
        nullptr
    ));
}