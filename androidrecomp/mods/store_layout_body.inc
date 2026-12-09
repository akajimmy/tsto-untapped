
  // 0: CanvasObject
  Offsets(menu, 0, 0, 0, out);
  const uint64_t e0 = Graphic(menu, At(0x3687a8) /* "BSE_GENR_ANCHOR" */, 0);
  page[0][0] = e0;
  AddChild(root, e0);
  SetSize(e0, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r4 = Width(e0);
  SetPosition(e0, out[0] + (std::round(std::round(menu_width * 0.5f) - float(r4)) + std::round(menu_width * 0.0f)), out[1] + (std::round(menu_height * 0.5f) + std::round(menu_height * 0.0203124993f)), 0.0f);
  Ref<uint8_t>(e0 + 0xcd) = 0;
  SetShown(e0, 0);

  // 1: CanvasObject2
  Offsets(menu, 1, 0, 0, out);
  const uint64_t e1 = Graphic(menu, At(0x3687a8) /* "BSE_GENR_ANCHOR" */, 0);
  page[0][1] = e1;
  AddChild(root, e1);
  SetSize(e1, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r10 = Left(e0);
  const int32_t r11 = Width(e1);
  const int32_t r12 = Width(e0);
  const float t13 = out[0] + (std::round(float(r12) * -110.75f) + float(r10 - r11));
  const int32_t r14 = Top(e0);
  const int32_t r15 = Height(e1);
  const int32_t r16 = Height(e0);
  SetPosition(e1, t13, out[1] + (std::round(float(r16) * -81.75f) + float(r14 - r15)), 0.0f);
  Ref<uint8_t>(e1 + 0xcd) = 0;
  SetShown(e1, 0);

  // 2: Base
  Offsets(menu, 2, 0, 0, out);
  const uint64_t e2 = Container(menu, arg);
  page[0][2] = e2;
  AddChild(root, e2);
  SetPosition(e2, out[0], out[1], 0.0f);

  // 3: CollectionsTitleBar
  Offsets(menu, 3, 0, 0, out);
  const uint64_t e3 = Container(menu, arg);
  page[0][3] = e3;
  AddChild(e2, e3);
  SetPosition(e3, out[0], out[1], 0.0f);

  // 4: StatusTitleTL
  Offsets(menu, 4, 0, 0, out);
  const uint64_t e4 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][4] = e4;
  AddChild(e3, e4);
  SetSize(e4, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r28 = Left(e1);
  const int32_t r29 = Width(e1);
  const float t30 = out[0] + (std::round(float(r29) * 0.25f) + float(r28));
  const int32_t r31 = Top(e1);
  const int32_t r32 = Height(e1);
  const int32_t r33 = Height(e1);
  SetPosition(e4, t30, out[1] + (std::round(float(r33) * 12.0f) + float(r32 + r31)), 0.0f);
  SetColour(e4, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 5: StatusTitleTR
  Offsets(menu, 5, 0, 0, out);
  const uint64_t e5 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][5] = e5;
  AddChild(e3, e5);
  SetSize(e5, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r39 = Left(e1);
  const int32_t r40 = Width(e1);
  const int32_t r41 = Width(e1);
  const float t42 = out[0] + (std::round(float(r41) * 223.0f) + float(r40 + r39));
  const int32_t r43 = Top(e1);
  const int32_t r44 = Height(e1);
  const int32_t r45 = Height(e1);
  SetPosition(e5, t42, out[1] + (std::round(float(r45) * 12.0f) + float(r44 + r43)), 0.0f);
  FlipAcross(e5);
  SetColour(e5, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 6: StatusTitleBaseB
  Offsets(menu, 6, 0, 0, out);
  const int32_t r50 = Width(e1);
  const float t51 = out[2] + std::round(float(r50) * 225.75f);
  const int32_t r52 = Height(e1);
  const uint64_t e6 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t51, out[3] + std::round(float(r52) * 8.75f));
  page[0][6] = e6;
  AddChild(e3, e6);
  SetSize(e6, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r55 = Left(e1);
  const int32_t r56 = Width(e1);
  const float t57 = out[0] + (std::round(float(r56) * 0.25f) + float(r55));
  const int32_t r58 = Top(e1);
  const int32_t r59 = Height(e1);
  const int32_t r60 = Height(e1);
  SetPosition(e6, t57, out[1] + (std::round(float(r60) * 14.0f) + float(r59 + r58)), 0.0f);

  // 7: StatusTitleBaseTMid
  Offsets(menu, 7, 0, 0, out);
  const int32_t r63 = Width(e1);
  const float t64 = out[2] + std::round(float(r63) * 221.75f);
  const int32_t r65 = Height(e1);
  const uint64_t e7 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t64, out[3] + std::round(float(r65) + float(r65)));
  page[0][7] = e7;
  AddChild(e3, e7);
  SetSize(e7, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r68 = Left(e1);
  const int32_t r69 = Width(e1);
  const int32_t r70 = Width(e1);
  const float t71 = out[0] + (std::round(float(r70) * 1.25f) + float(r69 + r68));
  const int32_t r72 = Top(e1);
  const int32_t r73 = Height(e1);
  const int32_t r74 = Height(e1);
  SetPosition(e7, t71, out[1] + (std::round(float(r74) * 12.0f) + float(r73 + r72)), 0.0f);

  // 8: CollectionsTitleText
  Offsets(menu, 8, 0, 0, out);
  const int32_t r77 = Width(e1);
  const float t78 = out[2] + std::round(float(r77) * 91.25f);
  const int32_t r79 = Height(e1);
  const uint64_t e8 = Button(menu, 8, 0, 0, 2, t78, out[3] + std::round(float(r79) * 9.25f));
  page[0][8] = e8;
  AddChild(e3, e8);
  const int32_t r81 = Left(e1);
  const int32_t r82 = Width(e1);
  const int32_t r83 = Width(e1);
  const float t84 = out[0] + (std::round(float(r83) * 66.0f) + float(r82 + r81));
  const int32_t r85 = Top(e1);
  const int32_t r86 = Height(e1);
  const int32_t r87 = Height(e1);
  SetPosition(e8, t84, out[1] + (std::round(float(r87) * 19.5f) + float(r86 + r85)), 0.0f);
  MoveBy(e8, float(int32_t(int32_t(int32_t(Ref<uint32_t>(e8 + 0xb8)) < 0 ? int32_t(Ref<uint32_t>(e8 + 0xb8)) + 1 : int32_t(Ref<uint32_t>(e8 + 0xb8))) >> 1)), 0.0f, 0.0f);

  // 9: CollectionsBottomBar
  Offsets(menu, 9, 0, 0, out);
  const uint64_t e9 = Container(menu, arg);
  page[0][9] = e9;
  AddChild(e2, e9);
  SetPosition(e9, out[0], out[1], 0.0f);

  // 10: StatusBottomBR
  Offsets(menu, 10, 0, 0, out);
  const uint64_t e10 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][10] = e10;
  AddChild(e9, e10);
  SetSize(e10, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r96 = Left(e1);
  const int32_t r97 = Width(e1);
  const int32_t r98 = Width(e1);
  const float t99 = out[0] + (std::round(float(r98) * 223.0f) + float(r97 + r96));
  const int32_t r100 = Top(e1);
  const int32_t r101 = Height(e1);
  const int32_t r102 = Height(e1);
  SetPosition(e10, t99, out[1] + (std::round(float(r102) * 120.25f) + float(r101 + r100)), 0.0f);
  FlipBoth(e10);
  SetColour(e10, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 11: StatusBottomBL
  Offsets(menu, 11, 0, 0, out);
  const uint64_t e11 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][11] = e11;
  AddChild(e9, e11);
  SetSize(e11, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r109 = Left(e1);
  const int32_t r110 = Width(e1);
  const float t111 = out[0] + (std::round(float(r110) * 0.25f) + float(r109));
  const int32_t r112 = Top(e1);
  const int32_t r113 = Height(e1);
  const int32_t r114 = Height(e1);
  SetPosition(e11, t111, out[1] + (std::round(float(r114) * 120.25f) + float(r113 + r112)), 0.0f);
  FlipDown(e11);
  SetColour(e11, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 12: StatusBottomBMidR
  Offsets(menu, 12, 0, 0, out);
  const int32_t r119 = Width(e1);
  const float t120 = out[2] + std::round(float(r119) * 191.5f);
  const int32_t r121 = Height(e1);
  const uint64_t e12 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t120, out[3] + std::round(float(r121) + float(r121)));
  page[0][12] = e12;
  AddChild(e9, e12);
  SetSize(e12, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r124 = Left(e1);
  const int32_t r125 = Width(e1);
  const int32_t r126 = Width(e1);
  const float t127 = out[0] + (std::round(float(r126) * 31.5f) + float(r125 + r124));
  const int32_t r128 = Top(e1);
  const int32_t r129 = Height(e1);
  const int32_t r130 = Height(e1);
  SetPosition(e12, t127, out[1] + (std::round(float(r130) * 120.25f) + float(r129 + r128)), 0.0f);

  // 13: StatusBottomBaseTR
  Offsets(menu, 13, 0, 0, out);
  const int32_t r133 = Width(e1);
  const float t134 = out[2] + std::round(float(r133) * 193.75f);
  const int32_t r135 = Height(e1);
  const uint64_t e13 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t134, out[3] + std::round(float(r135) * 1.5f));
  page[0][13] = e13;
  AddChild(e9, e13);
  SetSize(e13, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r138 = Left(e1);
  const int32_t r139 = Width(e1);
  const int32_t r140 = Width(e1);
  const float t141 = out[0] + (std::round(float(r140) * 31.25f) + float(r139 + r138));
  const int32_t r142 = Top(e1);
  const int32_t r143 = Height(e1);
  const int32_t r144 = Height(e1);
  SetPosition(e13, t141, out[1] + (std::round(float(r144) * 118.75f) + float(r143 + r142)), 0.0f);
  const uint64_t r146 = HasPart(menu, 0, 0, 0);
  uint64_t v183 = 0;
  if (uint32_t(r146) & 1) {

    // 14: CategoriesStatusBottomBMidL
    Offsets(menu, 14, 0, 0, out);
    const int32_t r148 = Width(e1);
    const float t149 = out[2] + std::round(float(r148) * 30.25f);
    const int32_t r150 = Height(e1);
    const uint64_t e14 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t149, out[3] + std::round(float(r150) + float(r150)));
    page[0][14] = e14;
    AddChild(e9, e14);
    SetSize(e14, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r153 = Left(e1);
    const int32_t r154 = Width(e1);
    const int32_t r155 = Width(e1);
    const float t156 = out[0] + (std::round(float(r155) * 1.25f) + float(r154 + r153));
    const int32_t r157 = Top(e1);
    const int32_t r158 = Height(e1);
    const int32_t r159 = Height(e1);
    SetPosition(e14, t156, out[1] + (std::round(float(r159) * 120.25f) + float(r158 + r157)), 0.0f);

    // 15: CategoriesStatusBottomBaseTL
    Offsets(menu, 15, 0, 0, out);
    const int32_t r162 = Width(e1);
    const float t163 = out[2] + std::round(float(r162) * 32.0f);
    const int32_t r164 = Height(e1);
    const uint64_t e15 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t163, out[3] + std::round(float(r164) * 1.5f));
    page[0][15] = e15;
    v183 = e15;
  } else {

    // 16: StatusBottomBMidL
    Offsets(menu, 16, 0, 0, out);
    const int32_t r166 = Width(e1);
    const float t167 = out[2] + std::round(float(r166) * 30.25f);
    const int32_t r168 = Height(e1);
    const uint64_t e16 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t167, out[3] + std::round(float(r168) + float(r168)));
    page[0][16] = e16;
    AddChild(e9, e16);
    SetSize(e16, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r171 = Left(e1);
    const int32_t r172 = Width(e1);
    const int32_t r173 = Width(e1);
    const float t174 = out[0] + (std::round(float(r173) * 1.25f) + float(r172 + r171));
    const int32_t r175 = Top(e1);
    const int32_t r176 = Height(e1);
    const int32_t r177 = Height(e1);
    SetPosition(e16, t174, out[1] + (std::round(float(r177) * 120.25f) + float(r176 + r175)), 0.0f);

    // 17: StatusBottomBaseTL
    Offsets(menu, 17, 0, 0, out);
    const int32_t r180 = Width(e1);
    const float t181 = out[2] + std::round(float(r180) * 32.0f);
    const int32_t r182 = Height(e1);
    const uint64_t e17 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t181, out[3] + std::round(float(r182) * 1.5f));
    page[0][17] = e17;
    v183 = e17;
  }
  AddChild(e9, v183);
  SetSize(v183, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r189 = Left(e1);
  const int32_t r190 = Width(e1);
  const float t191 = out[0] + (std::round(float(r190) * 0.25f) + float(r189));
  const int32_t r192 = Top(e1);
  const int32_t r193 = Height(e1);
  const int32_t r194 = Height(e1);
  SetPosition(v183, t191, out[1] + (std::round(float(r194) * 118.75f) + float(r193 + r192)), 0.0f);

  // 18: StatusBottomDivider
  Offsets(menu, 18, 0, 0, out);
  const int32_t r197 = Width(e1);
  const uint64_t e18 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb08))), out[2] + std::round(float(r197) * 225.75f), out[3] + 1.0f);
  page[0][18] = e18;
  AddChild(e9, e18);
  SetSize(e18, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r200 = Left(e1);
  const int32_t r201 = Width(e1);
  const float t202 = out[0] + (std::round(float(r201) * 0.25f) + float(r200));
  const int32_t r203 = Top(e1);
  const int32_t r204 = Height(e1);
  const int32_t r205 = Height(e1);
  SetPosition(e18, t202, out[1] + (std::round(float(r205) * 118.5f) + float(r204 + r203)), 0.0f);

  // 19: StatusTitleDivider
  Offsets(menu, 19, 0, 0, out);
  const int32_t r208 = Width(e1);
  const uint64_t e19 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb08))), out[2] + std::round(float(r208) * 225.75f), out[3] + 1.0f);
  page[0][19] = e19;
  AddChild(e9, e19);
  SetSize(e19, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r211 = Left(e1);
  const int32_t r212 = Width(e1);
  const float t213 = out[0] + (std::round(float(r212) * 0.25f) + float(r211));
  const int32_t r214 = Top(e1);
  const int32_t r215 = Height(e1);
  const int32_t r216 = Height(e1);
  SetPosition(e19, t213, out[1] + (std::round(float(r216) * 22.75f) + float(r215 + r214)), 0.0f);

  // 20: RightArrowButtonBase
  Offsets(menu, 20, 0, 0, out);
  const uint64_t e20 = Container(menu, arg);
  page[0][20] = e20;
  SetPosition(e20, out[0], out[1], 0.0f);

  // 21: ArrowR
  Offsets(menu, 21, 0, 0, out);
  const uint64_t e21 = Graphic(menu, At(0x3976de) /* "BUT_BILD_MENUARROW" */, 0);
  page[0][21] = e21;
  AddChild(e20, e21);
  SetSize(e21, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r223 = Width(e1);
  const float t224 = out[0] + std::round(float(r223) * 0.0f);
  const int32_t r225 = Height(e1);
  SetPosition(e21, t224, out[1] + std::round(float(r225) * 6.5f), 0.0f);
  FlipAcross(e21);
  SetColour(e21, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 22: RightArrowButtonHighlight
  Offsets(menu, 22, 0, 0, out);
  const uint64_t e22 = Container(menu, arg);
  page[0][22] = e22;
  SetPosition(e22, out[0], out[1], 0.0f);

  // 23: ArrowRHL
  Offsets(menu, 23, 0, 0, out);
  const uint64_t e23 = Graphic(menu, At(0x3976de) /* "BUT_BILD_MENUARROW" */, 0);
  page[0][23] = e23;
  AddChild(e22, e23);
  SetSize(e23, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r234 = Width(e1);
  const float t235 = out[0] + std::round(float(r234) * 0.0f);
  const int32_t r236 = Height(e1);
  SetPosition(e23, t235, out[1] + std::round(float(r236) * 6.5f), 0.0f);
  FlipAcross(e23);
  SetColour(e23, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd870))));

  // 24: RightArrowButton
  Offsets(menu, 24, 0, 0, out);
  const int32_t r241 = Width(e1);
  const int32_t r242 = Height(e1);
  const uint64_t e24 = TouchArea(menu, arg, 0x75da, std::round(float(r241) * 7.5f), std::round(float(r242) * 26.75f));
  Ref<uint64_t>(e24 + 0x138) = e20;
  Ref<uint64_t>(e24 + 0x140) = e22;
  page[0][24] = e24;
  AddChild(e2, e24);
  SetSize(e24, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r245 = Left(e1);
  const int32_t r246 = Width(e1);
  const int32_t r247 = Width(e1);
  const float t248 = out[0] + (std::round(float(r247) * 225.0f) + float(r246 + r245));
  const int32_t r249 = Top(e1);
  const int32_t r250 = Height(e1);
  const int32_t r251 = Height(e1);
  SetPosition(e24, t248, out[1] + (std::round(float(r251) * 55.5f) + float(r250 + r249)), 0.0f);

  // 25: LeftArrowButtonBase
  Offsets(menu, 25, 0, 0, out);
  const uint64_t e25 = Container(menu, arg);
  page[0][25] = e25;
  SetPosition(e25, out[0], out[1], 0.0f);

  // 26: ArrowL
  Offsets(menu, 26, 0, 0, out);
  const uint64_t e26 = Graphic(menu, At(0x3976de) /* "BUT_BILD_MENUARROW" */, 0);
  page[0][26] = e26;
  AddChild(e25, e26);
  SetSize(e26, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r258 = Width(e1);
  const float t259 = out[0] + std::round(float(r258) * 2.75f);
  const int32_t r260 = Height(e1);
  SetPosition(e26, t259, out[1] + std::round(float(r260) * 6.5f), 0.0f);
  SetColour(e26, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 27: LeftArrowButtonHighlight
  Offsets(menu, 27, 0, 0, out);
  const uint64_t e27 = Container(menu, arg);
  page[0][27] = e27;
  SetPosition(e27, out[0], out[1], 0.0f);

  // 28: ArrowLHL
  Offsets(menu, 28, 0, 0, out);
  const uint64_t e28 = Graphic(menu, At(0x3976de) /* "BUT_BILD_MENUARROW" */, 0);
  page[0][28] = e28;
  AddChild(e27, e28);
  SetSize(e28, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r268 = Width(e1);
  const float t269 = out[0] + std::round(float(r268) * 2.75f);
  const int32_t r270 = Height(e1);
  SetPosition(e28, t269, out[1] + std::round(float(r270) * 6.5f), 0.0f);
  SetColour(e28, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd870))));

  // 29: LeftArrowButton
  Offsets(menu, 29, 0, 0, out);
  const int32_t r274 = Width(e1);
  const int32_t r275 = Height(e1);
  const uint64_t e29 = TouchArea(menu, arg, 0x75d9, std::round(float(r274) * 7.5f), std::round(float(r275) * 26.75f));
  Ref<uint64_t>(e29 + 0x138) = e25;
  Ref<uint64_t>(e29 + 0x140) = e27;
  page[0][29] = e29;
  AddChild(e2, e29);
  SetSize(e29, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r278 = Left(e1);
  const int32_t r279 = Width(e1);
  const float t280 = out[0] + (std::round(float(r279) * -7.25f) + float(r278));
  const int32_t r281 = Top(e1);
  const int32_t r282 = Height(e1);
  const int32_t r283 = Height(e1);
  SetPosition(e29, t280, out[1] + (std::round(float(r283) * 55.5f) + float(r282 + r281)), 0.0f);

  // 30: CollectionsExitButtonBase
  Offsets(menu, 30, 0, 0, out);
  const uint64_t e30 = Graphic(menu, At(0x389699) /* "BUT_GENR_MENUBACKARROW" */, 0);
  page[0][30] = e30;
  SetSize(e30, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r287 = Width(e1);
  const float t288 = out[0] + std::round(float(r287) * 7.25f);
  const int32_t r289 = Height(e1);
  SetPosition(e30, t288, out[1] + std::round(float(r289) * 7.75f), 0.0f);
  SetColour(e30, Ref<uint32_t>(Ref<uint64_t>(At(0x1abcf88))));

  // 31: CollectionsExitButtonHighlight
  Offsets(menu, 31, 0, 0, out);
  const uint64_t e31 = Graphic(menu, At(0x389699) /* "BUT_GENR_MENUBACKARROW" */, 0);
  page[0][31] = e31;
  SetSize(e31, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r294 = Width(e1);
  const float t295 = out[0] + std::round(float(r294) * 7.25f);
  const int32_t r296 = Height(e1);
  SetPosition(e31, t295, out[1] + std::round(float(r296) * 7.75f), 0.0f);
  SetColour(e31, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb10))));

  // 32: CollectionsExitButton
  Offsets(menu, 32, 0, 0, out);
  const int32_t r300 = Width(e1);
  const int32_t r301 = Height(e1);
  const uint64_t e32 = TouchArea(menu, arg, 0x7e4, std::round(float(r300) * 22.25f), std::round(float(r301) * 17.25f));
  Ref<uint64_t>(e32 + 0x138) = e30;
  Ref<uint64_t>(e32 + 0x140) = e31;
  page[0][32] = e32;
  AddChild(e2, e32);
  SetSize(e32, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r304 = Left(e1);
  const int32_t r305 = Width(e1);
  const float t306 = out[0] + (std::round(float(r305) * -4.5f) + float(r304));
  const int32_t r307 = Top(e1);
  const int32_t r308 = Height(e1);
  const int32_t r309 = Height(e1);
  SetPosition(e32, t306, out[1] + (std::round(float(r309) * 6.5f) + float(r308 + r307)), 0.0f);

  // 33: HelpButtonBase
  Offsets(menu, 33, 0, 0, out);
  const uint64_t e33 = Graphic(menu, At(0x392768) /* "ICO_STOR_HELP" */, 0);
  page[0][33] = e33;
  SetSize(e33, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r313 = Width(e1);
  const float t314 = out[0] + std::round(float(r313) * 4.25f);
  const int32_t r315 = Height(e1);
  SetPosition(e33, t314, out[1] + std::round(float(r315) * 7.75f), 0.0f);
  SetColour(e33, Ref<uint32_t>(Ref<uint64_t>(At(0x1abcf88))));

  // 34: HelpButtonHighlight
  Offsets(menu, 34, 0, 0, out);
  const uint64_t e34 = Graphic(menu, At(0x392768) /* "ICO_STOR_HELP" */, 0);
  page[0][34] = e34;
  SetSize(e34, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r320 = Width(e1);
  const float t321 = out[0] + std::round(float(r320) * 4.25f);
  const int32_t r322 = Height(e1);
  SetPosition(e34, t321, out[1] + std::round(float(r322) * 7.75f), 0.0f);
  SetColour(e34, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb10))));

  // 35: HelpButton
  Offsets(menu, 35, 0, 0, out);
  const int32_t r326 = Width(e1);
  const int32_t r327 = Height(e1);
  const uint64_t e35 = TouchArea(menu, arg, 6, std::round(float(r326) * 13.5f), std::round(float(r327) * 16.5f));
  Ref<uint64_t>(e35 + 0x138) = e33;
  Ref<uint64_t>(e35 + 0x140) = e34;
  page[0][35] = e35;
  AddChild(e2, e35);
  SetSize(e35, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r330 = Left(e1);
  const int32_t r331 = Width(e1);
  const int32_t r332 = Width(e1);
  const float t333 = out[0] + (std::round(float(r332) * 197.75f) + float(r331 + r330));
  const int32_t r334 = Top(e1);
  const int32_t r335 = Height(e1);
  const int32_t r336 = Height(e1);
  SetPosition(e35, t333, out[1] + (std::round(float(r336) * 6.0f) + float(r335 + r334)), 0.0f);

  // 36: AboutButtonBase
  Offsets(menu, 36, 0, 0, out);
  const uint64_t e36 = Text(menu, 36, 0, 0, 0, 0);
  page[0][36] = e36;
  SetSize(e36, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r340 = Width(e1);
  const float t341 = out[0] + std::round(float(r340) * 6.0f);
  const int32_t r342 = Height(e1);
  SetPosition(e36, t341, out[1] + std::round(float(r342) * 2.5f), 0.0f);
  SetColour(e36, Ref<uint32_t>(Ref<uint64_t>(At(0x1abcf88))));

  // 37: AboutButtonHighlight
  Offsets(menu, 37, 0, 0, out);
  const uint64_t e37 = Text(menu, 37, 0, 0, 0, 0);
  page[0][37] = e37;
  SetSize(e37, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r347 = Width(e1);
  const float t348 = out[0] + std::round(float(r347) * 6.0f);
  const int32_t r349 = Height(e1);
  SetPosition(e37, t348, out[1] + std::round(float(r349) * 2.5f), 0.0f);
  SetColour(e37, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb10))));

  // 38: AboutButton
  Offsets(menu, 38, 0, 0, out);
  const int32_t r353 = Width(e1);
  const int32_t r354 = Height(e1);
  const uint64_t e38 = TouchArea(menu, arg, 0x76ac, std::round(float(r353) * 16.0f), std::round(float(r354) * 11.0f));
  Ref<uint64_t>(e38 + 0x138) = e36;
  Ref<uint64_t>(e38 + 0x140) = e37;
  page[0][38] = e38;
  AddChild(e2, e38);
  SetSize(e38, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r357 = Left(e1);
  const int32_t r358 = Width(e1);
  const int32_t r359 = Width(e1);
  const float t360 = out[0] + (std::round(float(r359) * 195.25f) + float(r358 + r357));
  const int32_t r361 = Top(e1);
  const int32_t r362 = Height(e1);
  const int32_t r363 = Height(e1);
  SetPosition(e38, t360, out[1] + (std::round(float(r363) * 11.5f) + float(r362 + r361)), 0.0f);

  // 39: ReplayVideoButtonBase
  Offsets(menu, 39, 0, 0, out);
  const uint64_t e39 = Graphic(menu, At(0x3cfb90) /* "ICO_BILD_REPLAYVIDEO" */, 0);
  page[0][39] = e39;
  SetSize(e39, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r367 = Width(e1);
  const float t368 = out[0] + std::round(float(r367) * 3.75f);
  const int32_t r369 = Height(e1);
  SetPosition(e39, t368, out[1] + std::round(float(r369) * 2.25f), 0.0f);
  SetColour(e39, Ref<uint32_t>(Ref<uint64_t>(At(0x1abcf88))));

  // 40: ReplayVideoButtonHighlight
  Offsets(menu, 40, 0, 0, out);
  const uint64_t e40 = Graphic(menu, At(0x3cfb90) /* "ICO_BILD_REPLAYVIDEO" */, 0);
  page[0][40] = e40;
  SetSize(e40, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r374 = Width(e1);
  const float t375 = out[0] + std::round(float(r374) * 3.75f);
  const int32_t r376 = Height(e1);
  SetPosition(e40, t375, out[1] + std::round(float(r376) * 2.25f), 0.0f);
  SetColour(e40, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb10))));

  // 41: ReplayVideoButton
  Offsets(menu, 41, 0, 0, out);
  const int32_t r380 = Width(e1);
  const int32_t r381 = Height(e1);
  const uint64_t e41 = TouchArea(menu, arg, 0x76ad, std::round(float(r380) * 13.5f), std::round(float(r381) * 11.0f));
  Ref<uint64_t>(e41 + 0x138) = e39;
  Ref<uint64_t>(e41 + 0x140) = e40;
  page[0][41] = e41;
  AddChild(e2, e41);
  SetSize(e41, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r384 = Left(e1);
  const int32_t r385 = Width(e1);
  const int32_t r386 = Width(e1);
  const float t387 = out[0] + (std::round(float(r386) * 197.75f) + float(r385 + r384));
  const int32_t r388 = Top(e1);
  const int32_t r389 = Height(e1);
  const int32_t r390 = Height(e1);
  SetPosition(e41, t387, out[1] + (std::round(float(r390) * 11.5f) + float(r389 + r388)), 0.0f);

  // 42: CloseButtonBase
  Offsets(menu, 42, 0, 0, out);
  const uint64_t e42 = Text(menu, 42, 0, 0, 0, 0);
  page[0][42] = e42;
  SetSize(e42, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r394 = Width(e1);
  const float t395 = out[0] + std::round(float(r394) * 4.25f);
  const int32_t r396 = Height(e1);
  SetPosition(e42, t395, out[1] + std::round(float(r396) * 2.75f), 0.0f);
  SetColour(e42, Ref<uint32_t>(Ref<uint64_t>(At(0x1abcf88))));

  // 43: CloseButtonHighlight
  Offsets(menu, 43, 0, 0, out);
  const uint64_t e43 = Text(menu, 43, 0, 0, 0, 0);
  page[0][43] = e43;
  SetSize(e43, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r401 = Width(e1);
  const float t402 = out[0] + std::round(float(r401) * 4.25f);
  const int32_t r403 = Height(e1);
  SetPosition(e43, t402, out[1] + std::round(float(r403) * 2.75f), 0.0f);
  SetColour(e43, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb10))));

  // 44: CloseButton
  Offsets(menu, 44, 0, 0, out);
  const int32_t r407 = Width(e1);
  const int32_t r408 = Height(e1);
  const uint64_t e44 = TouchArea(menu, arg, 0x76ab, std::round(float(r407) * 15.75f), std::round(float(r408) * 11.0f));
  Ref<uint64_t>(e44 + 0x138) = e42;
  Ref<uint64_t>(e44 + 0x140) = e43;
  page[0][44] = e44;
  AddChild(e2, e44);
  SetSize(e44, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r411 = Left(e1);
  const int32_t r412 = Width(e1);
  const int32_t r413 = Width(e1);
  const float t414 = out[0] + (std::round(float(r413) * 211.25f) + float(r412 + r411));
  const int32_t r415 = Top(e1);
  const int32_t r416 = Height(e1);
  const int32_t r417 = Height(e1);
  SetPosition(e44, t414, out[1] + (std::round(float(r417) * 11.5f) + float(r416 + r415)), 0.0f);

  // 45: BSECurrencyBar
  Offsets(menu, 45, 0, 0, out);
  const uint64_t e45 = Container(menu, arg);
  page[0][45] = e45;
  AddChild(root, e45);
  SetPosition(e45, out[0], out[1], 0.0f);

  // 46: BSECurrencyMid
  Offsets(menu, 46, 0, 0, out);
  const int32_t r423 = Width(e1);
  const float t424 = out[2] + std::round(float(r423) * 53.0f);
  const int32_t r425 = Height(e1);
  const uint64_t e46 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t424, out[3] + std::round(float(r425) * 11.0f));
  page[0][46] = e46;
  AddChild(e45, e46);
  SetSize(e46, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r428 = Left(e4);
  const int32_t r429 = Width(e4);
  const int32_t r430 = Width(e1);
  const float t431 = out[0] + (std::round(float(r430) * 0.0f) + float(r429 + r428));
  const int32_t r432 = Top(e4);
  const int32_t r433 = Height(e46);
  const int32_t r434 = Height(e1);
  SetPosition(e46, t431, out[1] + (std::round(float(r434) * -1.5f) + float(r432 - r433)), 0.0f);

  // 47: LeftBar
  Offsets(menu, 47, 0, 0, out);
  const uint64_t e47 = Container(menu, arg);
  page[0][47] = e47;
  AddChild(e45, e47);
  SetPosition(e47, out[0], out[1], 0.0f);

  // 48: BSECurrencyTL
  Offsets(menu, 48, 0, 0, out);
  const uint64_t e48 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][48] = e48;
  AddChild(e47, e48);
  SetSize(e48, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r442 = Left(e4);
  const int32_t r443 = Width(e1);
  const float t444 = out[0] + (std::round(float(r443) * 0.0f) + float(r442));
  const int32_t r445 = Top(e4);
  const int32_t r446 = Height(e48);
  const int32_t r447 = Height(e1);
  SetPosition(e48, t444, out[1] + (std::round(float(r447) * -10.5f) + float(r445 - r446)), 0.0f);
  SetColour(e48, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 49: BSECurrencyBL
  Offsets(menu, 49, 0, 0, out);
  const uint64_t e49 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][49] = e49;
  AddChild(e47, e49);
  SetSize(e49, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r453 = Left(e4);
  const int32_t r454 = Width(e1);
  const float t455 = out[0] + (std::round(float(r454) * 0.0f) + float(r453));
  const int32_t r456 = Top(e4);
  const int32_t r457 = Height(e49);
  const int32_t r458 = Height(e1);
  SetPosition(e49, t455, out[1] + (std::round(float(r458) * -1.5f) + float(r456 - r457)), 0.0f);
  FlipDown(e49);
  SetColour(e49, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 50: BSECurrencyLMid
  Offsets(menu, 50, 0, 0, out);
  const int32_t r463 = Width(e1);
  const float t464 = out[2] + std::round(float(r463) + float(r463));
  const int32_t r465 = Height(e1);
  const uint64_t e50 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t464, out[3] + std::round(float(r465) * 7.0f));
  page[0][50] = e50;
  AddChild(e47, e50);
  SetSize(e50, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r468 = Left(e4);
  const int32_t r469 = Width(e1);
  const float t470 = out[0] + (std::round(float(r469) * 0.0f) + float(r468));
  const int32_t r471 = Top(e4);
  const int32_t r472 = Height(e50);
  const int32_t r473 = Height(e1);
  SetPosition(e50, t470, out[1] + (std::round(float(r473) * -3.5f) + float(r471 - r472)), 0.0f);

  // 51: RightBar
  Offsets(menu, 51, 0, 0, out);
  const uint64_t e51 = Container(menu, arg);
  page[0][51] = e51;
  AddChild(e45, e51);
  SetPosition(e51, out[0], out[1], 0.0f);

  // 52: BSECurrencyBR
  Offsets(menu, 52, 0, 0, out);
  const uint64_t e52 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][52] = e52;
  AddChild(e51, e52);
  SetSize(e52, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r481 = Left(e4);
  const int32_t r482 = Width(e4);
  const int32_t r483 = Width(e1);
  const float t484 = out[0] + (std::round(float(r483) * 76.25f) + float(r482 + r481));
  const int32_t r485 = Top(e4);
  const int32_t r486 = Height(e52);
  const int32_t r487 = Height(e1);
  SetPosition(e52, t484, out[1] + (std::round(float(r487) * -1.5f) + float(r485 - r486)), 0.0f);
  FlipBoth(e52);
  SetColour(e52, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 53: BSECurrencyTR
  Offsets(menu, 53, 0, 0, out);
  const uint64_t e53 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][53] = e53;
  AddChild(e51, e53);
  SetSize(e53, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r494 = Left(e4);
  const int32_t r495 = Width(e4);
  const int32_t r496 = Width(e1);
  const float t497 = out[0] + (std::round(float(r496) * 76.25f) + float(r495 + r494));
  const int32_t r498 = Top(e4);
  const int32_t r499 = Height(e53);
  const int32_t r500 = Height(e1);
  SetPosition(e53, t497, out[1] + (std::round(float(r500) * -10.5f) + float(r498 - r499)), 0.0f);
  FlipAcross(e53);
  SetColour(e53, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 54: BSECurrencyRMid
  Offsets(menu, 54, 0, 0, out);
  const int32_t r505 = Width(e1);
  const float t506 = out[2] + std::round(float(r505) + float(r505));
  const int32_t r507 = Height(e1);
  const uint64_t e54 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t506, out[3] + std::round(float(r507) * 7.0f));
  page[0][54] = e54;
  AddChild(e51, e54);
  SetSize(e54, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r510 = Left(e4);
  const int32_t r511 = Width(e4);
  const int32_t r512 = Width(e1);
  const float t513 = out[0] + (std::round(float(r512) * 76.25f) + float(r511 + r510));
  const int32_t r514 = Top(e4);
  const int32_t r515 = Height(e54);
  const int32_t r516 = Height(e1);
  SetPosition(e54, t513, out[1] + (std::round(float(r516) * -3.5f) + float(r514 - r515)), 0.0f);

  // 55: BSECurrencyMidR
  Offsets(menu, 55, 0, 0, out);
  const int32_t r519 = Width(e1);
  const float t520 = out[2] + std::round(float(r519) * 23.25f);
  const int32_t r521 = Height(e1);
  const uint64_t e55 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t520, out[3] + std::round(float(r521) * 11.0f));
  page[0][55] = e55;
  AddChild(e51, e55);
  SetSize(e55, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r524 = Left(e4);
  const int32_t r525 = Width(e4);
  const int32_t r526 = Width(e1);
  const float t527 = out[0] + (std::round(float(r526) * 53.0f) + float(r525 + r524));
  const int32_t r528 = Top(e4);
  const int32_t r529 = Height(e55);
  const int32_t r530 = Height(e1);
  SetPosition(e55, t527, out[1] + (std::round(float(r530) * -1.5f) + float(r528 - r529)), 0.0f);

  // 56: GetMoreButtonBase
  Offsets(menu, 56, 0, 0, out);
  const uint64_t e56 = Container(menu, arg);
  page[0][56] = e56;
  SetPosition(e56, out[0], out[1], 0.0f);

  // 57: GetMoreArrowL
  Offsets(menu, 57, 0, 0, out);
  const uint64_t e57 = Graphic(menu, At(0x3687b8) /* "BUT_MHUD_ARROW_L_SM" */, 0);
  page[0][57] = e57;
  AddChild(e56, e57);
  SetSize(e57, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r537 = Width(e1);
  const float t538 = out[0] + std::round(float(r537) * 0.25f);
  const int32_t r539 = Height(e1);
  SetPosition(e57, t538, out[1] + std::round(float(r539) + float(r539)), 0.0f);
  SetColour(e57, 0xd03484ff);

  // 58: GetMoreArrowR
  Offsets(menu, 58, 0, 0, out);
  const int32_t r543 = Width(e1);
  const float t544 = out[2] + std::round(float(r543) * 22.5f);
  const int32_t r545 = Height(e1);
  const uint64_t e58 = Rect(menu, 0xd03484ff, t544, out[3] + std::round(float(r545) * 6.0f));
  page[0][58] = e58;
  AddChild(e56, e58);
  SetSize(e58, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r548 = Width(e1);
  const float t549 = out[0] + std::round(float(r548) * 3.75f);
  const int32_t r550 = Height(e1);
  SetPosition(e58, t549, out[1] + std::round(float(r550) + float(r550)), 0.0f);

  // 59: GetMoreText
  Offsets(menu, 59, 0, 0, out);
  const int32_t r553 = Width(e1);
  const float t554 = out[2] + std::round(float(r553) * 25.25f);
  const int32_t r555 = Height(e1);
  const uint64_t e59 = Button(menu, 59, 0, 0, 2, t554, out[3] + std::round(float(r555) * 5.0f));
  page[0][59] = e59;
  AddChild(e56, e59);
  const int32_t r557 = Width(e1);
  const float t558 = out[0] + std::round(float(r557) + float(r557));
  const int32_t r559 = Height(e1);
  SetPosition(e59, t558, out[1] + std::round(float(r559) * 6.75f), 0.0f);
  MoveBy(e59, float(int32_t(int32_t(int32_t(Ref<uint32_t>(e59 + 0xb8)) < 0 ? int32_t(Ref<uint32_t>(e59 + 0xb8)) + 1 : int32_t(Ref<uint32_t>(e59 + 0xb8))) >> 1)), 0.0f, 0.0f);

  // 60: GetMoreButtonHighlight
  Offsets(menu, 60, 0, 0, out);
  const uint64_t e60 = Container(menu, arg);
  page[0][60] = e60;
  SetPosition(e60, out[0], out[1], 0.0f);

  // 61: GetMoreArrowHLL
  Offsets(menu, 61, 0, 0, out);
  const uint64_t e61 = Graphic(menu, At(0x3687b8) /* "BUT_MHUD_ARROW_L_SM" */, 0);
  page[0][61] = e61;
  AddChild(e60, e61);
  SetSize(e61, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r567 = Width(e1);
  const float t568 = out[0] + std::round(float(r567) * 0.25f);
  const int32_t r569 = Height(e1);
  SetPosition(e61, t568, out[1] + std::round(float(r569) + float(r569)), 0.0f);
  SetColour(e61, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd870))));

  // 62: GetMoreArrowHLR
  Offsets(menu, 62, 0, 0, out);
  const int32_t r573 = Width(e1);
  const float t574 = out[2] + std::round(float(r573) * 22.5f);
  const int32_t r575 = Height(e1);
  const uint64_t e62 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd870))), t574, out[3] + std::round(float(r575) * 6.0f));
  page[0][62] = e62;
  AddChild(e60, e62);
  SetSize(e62, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r578 = Width(e1);
  const float t579 = out[0] + std::round(float(r578) * 3.75f);
  const int32_t r580 = Height(e1);
  SetPosition(e62, t579, out[1] + std::round(float(r580) + float(r580)), 0.0f);

  // 63: GetMoreTextHL
  Offsets(menu, 63, 0, 0, out);
  const int32_t r583 = Width(e1);
  const float t584 = out[2] + std::round(float(r583) * 25.25f);
  const int32_t r585 = Height(e1);
  const uint64_t e63 = Button(menu, 63, 0, 0, 2, t584, out[3] + std::round(float(r585) * 5.0f));
  page[0][63] = e63;
  AddChild(e60, e63);
  const int32_t r587 = Width(e1);
  const float t588 = out[0] + std::round(float(r587) + float(r587));
  const int32_t r589 = Height(e1);
  SetPosition(e63, t588, out[1] + std::round(float(r589) * 6.75f), 0.0f);
  SetColour(e63, 255);
  MoveBy(e63, float(int32_t(int32_t(int32_t(Ref<uint32_t>(e63 + 0xb8)) < 0 ? int32_t(Ref<uint32_t>(e63 + 0xb8)) + 1 : int32_t(Ref<uint32_t>(e63 + 0xb8))) >> 1)), 0.0f, 0.0f);

  // 64: GetMoreButton
  Offsets(menu, 64, 0, 0, out);
  const int32_t r594 = Width(e1);
  const int32_t r595 = Height(e1);
  const uint64_t e64 = TouchArea(menu, arg, 0, std::round(float(r594) * 27.25f), std::round(float(r595) * 10.0f));
  Ref<uint64_t>(e64 + 0x138) = e56;
  Ref<uint64_t>(e64 + 0x140) = e60;
  page[0][64] = e64;
  AddChild(e51, e64);
  SetSize(e64, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r598 = Left(e4);
  const int32_t r599 = Width(e4);
  const int32_t r600 = Width(e1);
  const float t601 = out[0] + (std::round(float(r600) * 52.0f) + float(r599 + r598));
  const int32_t r602 = Top(e4);
  const int32_t r603 = Height(e64);
  const int32_t r604 = Height(e1);
  SetPosition(e64, t601, out[1] + (std::round(float(r604) * -2.0f) + float(r602 - r603)), 0.0f);
  const uint64_t r606 = HasPart(menu, 2, 0, 0);
  if (uint32_t(r606) & 1) {

    // 65: StoreRightButtonGroup
    Offsets(menu, 65, 0, 0, out);
    const uint64_t e65 = Container(menu, arg);
    page[0][65] = e65;
    AddChild(root, e65);
    SetPosition(e65, out[0], out[1], 0.0f);

    // 66: StoreRightButtonBase
    Offsets(menu, 66, 0, 0, out);
    const uint64_t e66 = Container(menu, arg);
    page[0][66] = e66;
    SetPosition(e66, out[0], out[1], 0.0f);

    // 67: StoreRightRMid
    Offsets(menu, 67, 0, 0, out);
    const int32_t r613 = Width(e1);
    const float t614 = out[2] + std::round(float(r613) * 71.25f);
    const int32_t r615 = Height(e1);
    const uint64_t e67 = Rect(menu, 0x91f6ff, t614, out[3] + std::round(float(r615) * 16.5f));
    page[0][67] = e67;
    AddChild(e66, e67);
    SetSize(e67, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r618 = Width(e1);
    const float t619 = out[0] + std::round(float(r618) * 0.5f);
    const int32_t r620 = Height(e1);
    SetPosition(e67, t619, out[1] + std::round(float(r620) * 2.25f), 0.0f);
    Ref<uint8_t>(e67 + 0xcd) = 0;
    SetShown(e67, 0);

    // 68: BSE_STOR_BArrow_01
    Offsets(menu, 68, 0, 0, out);
    const uint64_t e68 = Text(menu, 68, 0, 0, 18, 0);
    page[0][68] = e68;
    AddChild(e66, e68);
    SetSize(e68, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r626 = Width(e1);
    const float t627 = out[0] + std::round(float(r626) * 0.5f);
    const int32_t r628 = Width(e1);
    const int32_t r629 = Width(e68);
    const int32_t r630 = Height(e1);
    const float t631 = out[1] + std::round(float(r630) * 2.25f);
    const int32_t r632 = Height(e1);
    const int32_t r633 = Height(e68);
    SetPosition(e68, t627 + std::round((std::round(float(r628) * 71.25f) * 0.5f) - (float(r629) * 0.5f)), t631 + std::round((std::round(float(r632) * 16.5f) * 0.5f) - (float(r633) * 0.5f)), 0.0f);

    // 69: StoreRightRightText
    Offsets(menu, 69, 0, 0, out);
    const int32_t r636 = Width(e1);
    const float t637 = out[2] + std::round(float(r636) * 45.5f);
    const int32_t r638 = Height(e1);
    const uint64_t e69 = Button(menu, 69, 0, 0, 4, t637, out[3] + std::round(float(r638) * 7.0f));
    page[0][69] = e69;
    AddChild(e66, e69);
    const int32_t r640 = Width(e1);
    const float t641 = out[0] + std::round(float(r640) * 17.5f);
    const int32_t r642 = Top(e67);
    const int32_t r643 = Height(e67);
    const int32_t r644 = Height(e69);
    SetPosition(e69, t641, out[1] + ((float(r643 - r644) * 0.5f) + float(r642)), 0.0f);

    // 70: StoreRightButtonHighlight
    Offsets(menu, 70, 0, 0, out);
    const uint64_t e70 = Container(menu, arg);
    page[0][70] = e70;
    SetPosition(e70, out[0], out[1], 0.0f);

    // 71: StoreRightRMid2
    Offsets(menu, 71, 0, 0, out);
    const int32_t r649 = Width(e1);
    const float t650 = out[2] + std::round(float(r649) * 71.25f);
    const int32_t r651 = Height(e1);
    const uint64_t e71 = Rect(menu, 0x91f6ff, t650, out[3] + std::round(float(r651) * 16.5f));
    page[0][71] = e71;
    AddChild(e70, e71);
    SetSize(e71, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r654 = Width(e1);
    const float t655 = out[0] + std::round(float(r654) * 0.5f);
    const int32_t r656 = Height(e1);
    SetPosition(e71, t655, out[1] + std::round(float(r656) * 2.25f), 0.0f);
    Ref<uint8_t>(e71 + 0xcd) = 0;
    SetShown(e71, 0);

    // 72: BSE_STOR_BArrow_01HL
    Offsets(menu, 72, 0, 0, out);
    const uint64_t e72 = Text(menu, 72, 0, 0, 18, 0);
    page[0][72] = e72;
    AddChild(e70, e72);
    SetSize(e72, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r662 = Width(e1);
    const float t663 = out[0] + std::round(float(r662) * 0.5f);
    const int32_t r664 = Width(e1);
    const int32_t r665 = Width(e72);
    const int32_t r666 = Height(e1);
    const float t667 = out[1] + std::round(float(r666) * 2.25f);
    const int32_t r668 = Height(e1);
    const int32_t r669 = Height(e72);
    SetPosition(e72, t663 + std::round((std::round(float(r664) * 71.25f) * 0.5f) - (float(r665) * 0.5f)), t667 + std::round((std::round(float(r668) * 16.5f) * 0.5f) - (float(r669) * 0.5f)), 0.0f);

    // 73: StoreRightRightTextHL
    Offsets(menu, 73, 0, 0, out);
    const int32_t r672 = Width(e1);
    const float t673 = out[2] + std::round(float(r672) * 45.5f);
    const int32_t r674 = Height(e1);
    const uint64_t e73 = Button(menu, 73, 0, 0, 4, t673, out[3] + std::round(float(r674) * 7.0f));
    page[0][73] = e73;
    AddChild(e70, e73);
    const int32_t r676 = Width(e1);
    const float t677 = out[0] + std::round(float(r676) * 17.5f);
    const int32_t r678 = Top(e71);
    const int32_t r679 = Height(e71);
    const int32_t r680 = Height(e73);
    SetPosition(e73, t677, out[1] + ((float(r679 - r680) * 0.5f) + float(r678)), 0.0f);
    SetColour(e73, 255);

    // 74: StoreRightButton
    Offsets(menu, 74, 0, 0, out);
    const int32_t r684 = Width(e1);
    const int32_t r685 = Height(e1);
    const uint64_t e74 = TouchArea(menu, arg, 0xaa2b, std::round(float(r684) * 75.0f), std::round(float(r685) * 18.75f));
    Ref<uint64_t>(e74 + 0x138) = e66;
    Ref<uint64_t>(e74 + 0x140) = e70;
    page[0][74] = e74;
    AddChild(e65, e74);
    SetSize(e74, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r688 = Left(e4);
    const int32_t r689 = Width(e4);
    const int32_t r690 = Width(e1);
    const float t691 = out[0] + (std::round(float(r690) * 153.75f) + float(r689 + r688));
    const int32_t r692 = Top(e4);
    const int32_t r693 = Height(e4);
    const int32_t r694 = Height(e1);
    SetPosition(e74, t691, out[1] + (std::round(float(r694) * 125.0f) + float(r693 + r692)), 0.0f);

    // 75: StoreRightRightIcon
    Offsets(menu, 75, 0, 0, out);
    const uint64_t e75 = Text(menu, 75, 0, 0, 18, 0);
    page[0][75] = e75;
    AddChild(e65, e75);
    SetSize(e75, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r699 = Left(e4);
    const int32_t r700 = Width(e4);
    const int32_t r701 = Width(e1);
    const float t702 = out[0] + (std::round(float(r701) * 158.25f) + float(r700 + r699));
    const int32_t r703 = Width(e1);
    const int32_t r704 = Width(e75);
    const int32_t r705 = Top(e4);
    const int32_t r706 = Height(e4);
    const int32_t r707 = Height(e1);
    const float t708 = out[1] + (std::round(float(r707) * 130.0f) + float(r706 + r705));
    const int32_t r709 = Height(e1);
    const int32_t r710 = Height(e75);
    SetPosition(e75, t702 + std::round((std::round(float(r703) * 9.5f) * 0.5f) - (float(r704) * 0.5f)), t708 + std::round((std::round(float(r709) * 11.25f) * 0.5f) - (float(r710) * 0.5f)), 0.0f);

    // 76: StoreButtonLeftGroup
    Offsets(menu, 76, 0, 0, out);
    const uint64_t e76 = Container(menu, arg);
    page[0][76] = e76;
    AddChild(root, e76);
    SetPosition(e76, out[0], out[1], 0.0f);

    // 77: StoreLeftButtonBase
    Offsets(menu, 77, 0, 0, out);
    const uint64_t e77 = Container(menu, arg);
    page[0][77] = e77;
    SetPosition(e77, out[0], out[1], 0.0f);

    // 78: StoreLeftRMid
    Offsets(menu, 78, 0, 0, out);
    const int32_t r718 = Width(e1);
    const float t719 = out[2] + std::round(float(r718) * 71.25f);
    const int32_t r720 = Height(e1);
    const uint64_t e78 = Rect(menu, 0x91f6ff, t719, out[3] + std::round(float(r720) * 16.5f));
    page[0][78] = e78;
    AddChild(e77, e78);
    SetSize(e78, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r723 = Width(e1);
    const float t724 = out[0] + std::round(float(r723) * 1.75f);
    const int32_t r725 = Height(e1);
    SetPosition(e78, t724, out[1] + std::round(float(r725) * 2.25f), 0.0f);
    Ref<uint8_t>(e78 + 0xcd) = 0;
    SetShown(e78, 0);

    // 79: LBSE_STOR_BArrow_01
    Offsets(menu, 79, 0, 0, out);
    const uint64_t e79 = Text(menu, 79, 0, 0, 18, 0);
    page[0][79] = e79;
    AddChild(e77, e79);
    SetSize(e79, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r731 = Width(e1);
    const float t732 = out[0] + std::round(float(r731) * 1.75f);
    const int32_t r733 = Width(e1);
    const int32_t r734 = Width(e79);
    const int32_t r735 = Height(e1);
    const float t736 = out[1] + std::round(float(r735) * 2.25f);
    const int32_t r737 = Height(e1);
    const int32_t r738 = Height(e79);
    SetPosition(e79, t732 + std::round((std::round(float(r733) * 71.25f) * 0.5f) - (float(r734) * 0.5f)), t736 + std::round((std::round(float(r737) * 16.5f) * 0.5f) - (float(r738) * 0.5f)), 0.0f);

    // 80: StoreLeftText
    Offsets(menu, 80, 0, 0, out);
    const int32_t r741 = Width(e1);
    const float t742 = out[2] + std::round(float(r741) * 45.5f);
    const int32_t r743 = Height(e1);
    const uint64_t e80 = Button(menu, 80, 0, 0, 4, t742, out[3] + std::round(float(r743) * 7.0f));
    page[0][80] = e80;
    AddChild(e77, e80);
    const int32_t r745 = Width(e1);
    const float t746 = out[0] + std::round(float(r745) * 17.0f);
    const int32_t r747 = Top(e78);
    const int32_t r748 = Height(e78);
    const int32_t r749 = Height(e80);
    SetPosition(e80, t746, out[1] + ((float(r748 - r749) * 0.5f) + float(r747)), 0.0f);

    // 81: StoreLeftButtonHighlight
    Offsets(menu, 81, 0, 0, out);
    const uint64_t e81 = Container(menu, arg);
    page[0][81] = e81;
    SetPosition(e81, out[0], out[1], 0.0f);

    // 82: StoreLeftRMid2
    Offsets(menu, 82, 0, 0, out);
    const int32_t r754 = Width(e1);
    const float t755 = out[2] + std::round(float(r754) * 71.25f);
    const int32_t r756 = Height(e1);
    const uint64_t e82 = Rect(menu, 0x91f6ff, t755, out[3] + std::round(float(r756) * 16.5f));
    page[0][82] = e82;
    AddChild(e81, e82);
    SetSize(e82, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r759 = Width(e1);
    const float t760 = out[0] + std::round(float(r759) * 1.75f);
    const int32_t r761 = Height(e1);
    SetPosition(e82, t760, out[1] + std::round(float(r761) * 2.25f), 0.0f);
    Ref<uint8_t>(e82 + 0xcd) = 0;
    SetShown(e82, 0);

    // 83: LBSE_STOR_BArrow_01HL
    Offsets(menu, 83, 0, 0, out);
    const uint64_t e83 = Text(menu, 83, 0, 0, 18, 0);
    page[0][83] = e83;
    AddChild(e81, e83);
    SetSize(e83, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r767 = Width(e1);
    const float t768 = out[0] + std::round(float(r767) * 1.75f);
    const int32_t r769 = Width(e1);
    const int32_t r770 = Width(e83);
    const int32_t r771 = Height(e1);
    const float t772 = out[1] + std::round(float(r771) * 2.25f);
    const int32_t r773 = Height(e1);
    const int32_t r774 = Height(e83);
    SetPosition(e83, t768 + std::round((std::round(float(r769) * 71.25f) * 0.5f) - (float(r770) * 0.5f)), t772 + std::round((std::round(float(r773) * 16.5f) * 0.5f) - (float(r774) * 0.5f)), 0.0f);

    // 84: StoreLeftTextHL
    Offsets(menu, 84, 0, 0, out);
    const int32_t r777 = Width(e1);
    const float t778 = out[2] + std::round(float(r777) * 45.5f);
    const int32_t r779 = Height(e1);
    const uint64_t e84 = Button(menu, 84, 0, 0, 4, t778, out[3] + std::round(float(r779) * 7.0f));
    page[0][84] = e84;
    AddChild(e81, e84);
    const int32_t r781 = Width(e1);
    const float t782 = out[0] + std::round(float(r781) * 17.0f);
    const int32_t r783 = Top(e82);
    const int32_t r784 = Height(e82);
    const int32_t r785 = Height(e84);
    SetPosition(e84, t782, out[1] + ((float(r784 - r785) * 0.5f) + float(r783)), 0.0f);
    SetColour(e84, 255);

    // 85: StoreLeftButton
    Offsets(menu, 85, 0, 0, out);
    const int32_t r789 = Width(e1);
    const int32_t r790 = Height(e1);
    const uint64_t e85 = TouchArea(menu, arg, 0xaa2c, std::round(float(r789) * 73.75f), std::round(float(r790) * 19.5f));
    Ref<uint64_t>(e85 + 0x138) = e77;
    Ref<uint64_t>(e85 + 0x140) = e81;
    page[0][85] = e85;
    AddChild(e76, e85);
    SetSize(e85, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r793 = Left(e4);
    const int32_t r794 = Width(e1);
    const float t795 = out[0] + (std::round(float(r794) * -4.25f) + float(r793));
    const int32_t r796 = Top(e4);
    const int32_t r797 = Height(e4);
    const int32_t r798 = Height(e1);
    SetPosition(e85, t795, out[1] + (std::round(float(r798) * 125.25f) + float(r797 + r796)), 0.0f);

    // 86: StoreLeftIcon
    Offsets(menu, 86, 0, 0, out);
    const uint64_t e86 = Text(menu, 86, 0, 0, 18, 0);
    page[0][86] = e86;
    AddChild(e76, e86);
    SetSize(e86, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r803 = Left(e4);
    const int32_t r804 = Width(e1);
    const float t805 = out[0] + (std::round(float(r804) * 1.25f) + float(r803));
    const int32_t r806 = Width(e1);
    const int32_t r807 = Width(e86);
    const int32_t r808 = Top(e4);
    const int32_t r809 = Height(e4);
    const int32_t r810 = Height(e1);
    const float t811 = out[1] + (std::round(float(r810) * 129.75f) + float(r809 + r808));
    const int32_t r812 = Height(e1);
    const int32_t r813 = Height(e86);
    SetPosition(e86, t805 + std::round((std::round(float(r806) * 9.5f) * 0.5f) - (float(r807) * 0.5f)), t811 + std::round((std::round(float(r812) * 11.25f) * 0.5f) - (float(r813) * 0.5f)), 0.0f);

    // 87: StoreButtonCenterGroup
    Offsets(menu, 87, 0, 0, out);
    const uint64_t e87 = Container(menu, arg);
    page[0][87] = e87;
    AddChild(root, e87);
    SetPosition(e87, out[0], out[1], 0.0f);

    // 88: StoreCenterButtonBase
    Offsets(menu, 88, 0, 0, out);
    const uint64_t e88 = Container(menu, arg);
    page[0][88] = e88;
    SetPosition(e88, out[0], out[1], 0.0f);

    // 89: StoreCenterRMid
    Offsets(menu, 89, 0, 0, out);
    const int32_t r821 = Width(e1);
    const float t822 = out[2] + std::round(float(r821) * 71.25f);
    const int32_t r823 = Height(e1);
    const uint64_t e89 = Rect(menu, 0x91f6ff, t822, out[3] + std::round(float(r823) * 16.5f));
    page[0][89] = e89;
    AddChild(e88, e89);
    SetSize(e89, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r826 = Width(e1);
    const float t827 = out[0] + std::round(float(r826) * 0.25f);
    const int32_t r828 = Height(e1);
    SetPosition(e89, t827, out[1] + std::round(float(r828) * 2.25f), 0.0f);
    Ref<uint8_t>(e89 + 0xcd) = 0;
    SetShown(e89, 0);

    // 90: CBSE_STOR_BArrow_01
    Offsets(menu, 90, 0, 0, out);
    const uint64_t e90 = Text(menu, 90, 0, 0, 18, 0);
    page[0][90] = e90;
    AddChild(e88, e90);
    SetSize(e90, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r834 = Width(e1);
    const float t835 = out[0] + std::round(float(r834) * 0.25f);
    const int32_t r836 = Width(e1);
    const int32_t r837 = Width(e90);
    const int32_t r838 = Height(e1);
    const float t839 = out[1] + std::round(float(r838) * 2.25f);
    const int32_t r840 = Height(e1);
    const int32_t r841 = Height(e90);
    SetPosition(e90, t835 + std::round((std::round(float(r836) * 71.25f) * 0.5f) - (float(r837) * 0.5f)), t839 + std::round((std::round(float(r840) * 16.5f) * 0.5f) - (float(r841) * 0.5f)), 0.0f);

    // 91: StoreCenterText
    Offsets(menu, 91, 0, 0, out);
    const int32_t r844 = Width(e1);
    const float t845 = out[2] + std::round(float(r844) * 45.5f);
    const int32_t r846 = Height(e1);
    const uint64_t e91 = Button(menu, 91, 0, 0, 4, t845, out[3] + std::round(float(r846) * 7.0f));
    page[0][91] = e91;
    AddChild(e88, e91);
    const int32_t r848 = Width(e1);
    const float t849 = out[0] + std::round(float(r848) * 15.5f);
    const int32_t r850 = Top(e89);
    const int32_t r851 = Height(e89);
    const int32_t r852 = Height(e91);
    SetPosition(e91, t849, out[1] + ((float(r851 - r852) * 0.5f) + float(r850)), 0.0f);

    // 92: StoreCenterButtonHighlight
    Offsets(menu, 92, 0, 0, out);
    const uint64_t e92 = Container(menu, arg);
    page[0][92] = e92;
    SetPosition(e92, out[0], out[1], 0.0f);

    // 93: StoreCenterRMid2
    Offsets(menu, 93, 0, 0, out);
    const int32_t r857 = Width(e1);
    const float t858 = out[2] + std::round(float(r857) * 71.25f);
    const int32_t r859 = Height(e1);
    const uint64_t e93 = Rect(menu, 0x91f6ff, t858, out[3] + std::round(float(r859) * 16.5f));
    page[0][93] = e93;
    AddChild(e92, e93);
    SetSize(e93, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r862 = Width(e1);
    const float t863 = out[0] + std::round(float(r862) * 0.25f);
    const int32_t r864 = Height(e1);
    SetPosition(e93, t863, out[1] + std::round(float(r864) * 2.25f), 0.0f);
    Ref<uint8_t>(e93 + 0xcd) = 0;
    SetShown(e93, 0);

    // 94: CBSE_STOR_BArrow_01HL
    Offsets(menu, 94, 0, 0, out);
    const uint64_t e94 = Text(menu, 94, 0, 0, 18, 0);
    page[0][94] = e94;
    AddChild(e92, e94);
    SetSize(e94, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r870 = Width(e1);
    const float t871 = out[0] + std::round(float(r870) * 0.25f);
    const int32_t r872 = Width(e1);
    const int32_t r873 = Width(e94);
    const int32_t r874 = Height(e1);
    const float t875 = out[1] + std::round(float(r874) * 2.25f);
    const int32_t r876 = Height(e1);
    const int32_t r877 = Height(e94);
    SetPosition(e94, t871 + std::round((std::round(float(r872) * 71.25f) * 0.5f) - (float(r873) * 0.5f)), t875 + std::round((std::round(float(r876) * 16.5f) * 0.5f) - (float(r877) * 0.5f)), 0.0f);

    // 95: StoreCenterTextHL
    Offsets(menu, 95, 0, 0, out);
    const int32_t r880 = Width(e1);
    const float t881 = out[2] + std::round(float(r880) * 45.5f);
    const int32_t r882 = Height(e1);
    const uint64_t e95 = Button(menu, 95, 0, 0, 4, t881, out[3] + std::round(float(r882) * 7.0f));
    page[0][95] = e95;
    AddChild(e92, e95);
    const int32_t r884 = Width(e1);
    const float t885 = out[0] + std::round(float(r884) * 15.5f);
    const int32_t r886 = Top(e93);
    const int32_t r887 = Height(e93);
    const int32_t r888 = Height(e95);
    SetPosition(e95, t885, out[1] + ((float(r887 - r888) * 0.5f) + float(r886)), 0.0f);
    SetColour(e95, 255);

    // 96: StoreCenterButton
    Offsets(menu, 96, 0, 0, out);
    const int32_t r892 = Width(e1);
    const int32_t r893 = Height(e1);
    const uint64_t e96 = TouchArea(menu, arg, 0xaa2d, std::round(float(r892) * 71.75f), std::round(float(r893) * 19.5f));
    Ref<uint64_t>(e96 + 0x138) = e88;
    Ref<uint64_t>(e96 + 0x140) = e92;
    page[0][96] = e96;
    AddChild(e87, e96);
    SetSize(e96, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r896 = Left(e4);
    const int32_t r897 = Width(e4);
    const int32_t r898 = Width(e1);
    const float t899 = out[0] + (std::round(float(r898) * 74.75f) + float(r897 + r896));
    const int32_t r900 = Top(e4);
    const int32_t r901 = Height(e4);
    const int32_t r902 = Height(e1);
    SetPosition(e96, t899, out[1] + (std::round(float(r902) * 125.25f) + float(r901 + r900)), 0.0f);

    // 97: StoreCenterIcon
    Offsets(menu, 97, 0, 0, out);
    const uint64_t e97 = Text(menu, 97, 0, 0, 18, 0);
    page[0][97] = e97;
    AddChild(e87, e97);
    SetSize(e97, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r907 = Left(e4);
    const int32_t r908 = Width(e4);
    const int32_t r909 = Width(e1);
    const float t910 = out[0] + (std::round(float(r909) * 78.75f) + float(r908 + r907));
    const int32_t r911 = Width(e1);
    const int32_t r912 = Width(e97);
    const int32_t r913 = Top(e4);
    const int32_t r914 = Height(e4);
    const int32_t r915 = Height(e1);
    const float t916 = out[1] + (std::round(float(r915) * 129.75f) + float(r914 + r913));
    const int32_t r917 = Height(e1);
    const int32_t r918 = Height(e97);
    SetPosition(e97, t910 + std::round((std::round(float(r911) * 9.5f) * 0.5f) - (float(r912) * 0.5f)), t916 + std::round((std::round(float(r917) * 11.25f) * 0.5f) - (float(r918) * 0.5f)), 0.0f);
  }
  const uint64_t r933 = HasPart(menu, 3, 0, 0);
  if (uint32_t(r933) & 1) {

    // 98: CharacterSetsButtonGroup
    Offsets(menu, 98, 0, 0, out);
    const uint64_t e98 = Container(menu, arg);
    page[0][98] = e98;
    AddChild(root, e98);
    SetPosition(e98, out[0], out[1], 0.0f);

    // 99: AnchorObjectc3
    Offsets(menu, 99, 0, 0, out);
    const uint64_t e99 = Graphic(menu, At(0x3687a8) /* "BSE_GENR_ANCHOR" */, 0);
    page[0][99] = e99;
    AddChild(e98, e99);
    SetSize(e99, out[4] + 1.0f, out[5] + 1.0f);
    SetPosition(e99, out[0] + (std::round(menu_width * 0.0f) + std::round(menu_width * 0.0f)), out[1] + (std::round(menu_height) + std::round(menu_height * -0.00312500005f)), 0.0f);
    Ref<uint8_t>(e99 + 0xcd) = 0;
    SetShown(e99, 0);

    // 100: CharacterSetsButtonBase
    Offsets(menu, 100, 0, 0, out);
    const uint64_t e100 = Container(menu, arg);
    page[0][100] = e100;
    SetPosition(e100, out[0], out[1], 0.0f);

    // 101: CharacterSetsButtonBaseL
    Offsets(menu, 101, 0, 0, out);
    const uint64_t e101 = Text(menu, 101, 0, 0, 18, 0);
    page[0][101] = e101;
    AddChild(e100, e101);
    SetSize(e101, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r947 = Width(e99);
    const float t948 = out[0] + std::round(float(r947) * 0.0f);
    const int32_t r949 = Width(e99);
    const int32_t r950 = Width(e101);
    const int32_t r951 = Height(e99);
    const float t952 = out[1] + std::round(float(r951) * 0.0f);
    const int32_t r953 = Height(e99);
    const int32_t r954 = Height(e101);
    SetPosition(e101, t948 + std::round((std::round(float(r949) * 20.75f) * 0.5f) - (float(r950) * 0.5f)), t952 + std::round((std::round(float(r953) * 20.75f) * 0.5f) - (float(r954) * 0.5f)), 0.0f);

    // 102: CharacterSetsButtonHighlight
    Offsets(menu, 102, 0, 0, out);
    const uint64_t e102 = Container(menu, arg);
    page[0][102] = e102;
    SetPosition(e102, out[0], out[1], 0.0f);

    // 103: CharacterSetsButtonBaseLHL
    Offsets(menu, 103, 0, 0, out);
    const uint64_t e103 = Text(menu, 103, 0, 0, 18, 0);
    page[0][103] = e103;
    AddChild(e102, e103);
    SetSize(e103, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r961 = Width(e99);
    const float t962 = out[0] + std::round(float(r961) * 0.0f);
    const int32_t r963 = Width(e99);
    const int32_t r964 = Width(e103);
    const int32_t r965 = Height(e99);
    const float t966 = out[1] + std::round(float(r965) * 0.0f);
    const int32_t r967 = Height(e99);
    const int32_t r968 = Height(e103);
    SetPosition(e103, t962 + std::round((std::round(float(r963) * 20.75f) * 0.5f) - (float(r964) * 0.5f)), t966 + std::round((std::round(float(r967) * 20.75f) * 0.5f) - (float(r968) * 0.5f)), 0.0f);

    // 104: CharacterSetsButton
    Offsets(menu, 104, 0, 0, out);
    const int32_t r971 = Width(e99);
    const int32_t r972 = Height(e99);
    const uint64_t e104 = TouchArea(menu, arg, 0x76af, std::round(float(r971) * 20.75f), std::round(float(r972) * 20.75f));
    Ref<uint64_t>(e104 + 0x138) = e100;
    Ref<uint64_t>(e104 + 0x140) = e102;
    page[0][104] = e104;
    AddChild(e98, e104);
    SetSize(e104, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r975 = Left(e99);
    const int32_t r976 = Width(e99);
    const int32_t r977 = Width(e99);
    const float t978 = out[0] + (std::round(float(r977) * 0.75f) + float(r976 + r975));
    const int32_t r979 = Top(e99);
    const int32_t r980 = Height(e104);
    const int32_t r981 = Height(e99);
    SetPosition(e104, t978, out[1] + (std::round(float(r981) * 0.0f) + float(r979 - r980)), 0.0f);

    // 105: CharacterSetsIcon
    Offsets(menu, 105, 0, 0, out);
    const uint64_t e105 = Text(menu, 105, 0, 0, 18, 0);
    page[0][105] = e105;
    AddChild(e98, e105);
    SetSize(e105, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r986 = Left(e99);
    const int32_t r987 = Width(e99);
    const int32_t r988 = Width(e99);
    const float t989 = out[0] + (std::round(float(r988) * 7.25f) + float(r987 + r986));
    const int32_t r990 = Width(e99);
    const int32_t r991 = Width(e105);
    const int32_t r992 = Top(e99);
    const int32_t r993 = Height(e99);
    const int32_t r994 = Height(e99);
    const float t995 = out[1] + (std::round(float(r992) - std::round(float(r993) * 18.75f)) + std::round(float(r994) * -0.75f));
    const int32_t r996 = Height(e99);
    const int32_t r997 = Height(e105);
    SetPosition(e105, t989 + std::round((std::round(float(r990) * 7.75f) * 0.5f) - (float(r991) * 0.5f)), t995 + std::round((std::round(float(r996) * 18.75f) * 0.5f) - (float(r997) * 0.5f)), 0.0f);

    // 106: InventoryButtonGroup
    Offsets(menu, 106, 0, 0, out);
    const uint64_t e106 = Container(menu, arg);
    page[0][106] = e106;
    AddChild(root, e106);
    SetPosition(e106, out[0], out[1], 0.0f);

    // 107: AnchorObjectc2
    Offsets(menu, 107, 0, 0, out);
    const uint64_t e107 = Graphic(menu, At(0x3687a8) /* "BSE_GENR_ANCHOR" */, 0);
    page[0][107] = e107;
    AddChild(e106, e107);
    SetSize(e107, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1005 = Width(e107);
    const float t1006 = out[0] + (std::round(std::round(menu_width * 0.0f) - float(r1005)) + std::round(menu_width * -0.010416667f));
    const int32_t r1007 = Height(e107);
    SetPosition(e107, t1006, out[1] + (std::round(std::round(menu_height) - float(r1007)) + std::round(menu_height * 0.0f)), 0.0f);
    Ref<uint8_t>(e107 + 0xcd) = 0;
    SetShown(e107, 0);

    // 108: InventoryButtonBase
    Offsets(menu, 108, 0, 0, out);
    const uint64_t e108 = Container(menu, arg);
    page[0][108] = e108;
    SetPosition(e108, out[0], out[1], 0.0f);

    // 109: InventoryButtonBaseL
    Offsets(menu, 109, 0, 0, out);
    const uint64_t e109 = Text(menu, 109, 0, 0, 18, 0);
    page[0][109] = e109;
    AddChild(e108, e109);
    SetSize(e109, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1015 = Width(e107);
    const float t1016 = out[0] + std::round(float(r1015) * 0.0f);
    const int32_t r1017 = Width(e107);
    const int32_t r1018 = Width(e109);
    const int32_t r1019 = Height(e107);
    const float t1020 = out[1] + std::round(float(r1019) * 0.0f);
    const int32_t r1021 = Height(e107);
    const int32_t r1022 = Height(e109);
    SetPosition(e109, t1016 + std::round((std::round(float(r1017) * 20.75f) * 0.5f) - (float(r1018) * 0.5f)), t1020 + std::round((std::round(float(r1021) * 20.75f) * 0.5f) - (float(r1022) * 0.5f)), 0.0f);

    // 110: InventoryButtonHighlight
    Offsets(menu, 110, 0, 0, out);
    const uint64_t e110 = Container(menu, arg);
    page[0][110] = e110;
    SetPosition(e110, out[0], out[1], 0.0f);

    // 111: InventoryButtonBaseLHL
    Offsets(menu, 111, 0, 0, out);
    const uint64_t e111 = Text(menu, 111, 0, 0, 18, 0);
    page[0][111] = e111;
    AddChild(e110, e111);
    SetSize(e111, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1029 = Width(e107);
    const float t1030 = out[0] + std::round(float(r1029) * 0.0f);
    const int32_t r1031 = Width(e107);
    const int32_t r1032 = Width(e111);
    const int32_t r1033 = Height(e107);
    const float t1034 = out[1] + std::round(float(r1033) * 0.0f);
    const int32_t r1035 = Height(e107);
    const int32_t r1036 = Height(e111);
    SetPosition(e111, t1030 + std::round((std::round(float(r1031) * 20.75f) * 0.5f) - (float(r1032) * 0.5f)), t1034 + std::round((std::round(float(r1035) * 20.75f) * 0.5f) - (float(r1036) * 0.5f)), 0.0f);

    // 112: InventoryButton
    Offsets(menu, 112, 0, 0, out);
    const int32_t r1039 = Width(e107);
    const int32_t r1040 = Height(e107);
    const uint64_t e112 = TouchArea(menu, arg, 0x76ae, std::round(float(r1039) * 20.75f), std::round(float(r1040) * 20.75f));
    Ref<uint64_t>(e112 + 0x138) = e108;
    Ref<uint64_t>(e112 + 0x140) = e110;
    page[0][112] = e112;
    AddChild(e106, e112);
    SetSize(e112, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1043 = Left(e107);
    const int32_t r1044 = Width(e107);
    const int32_t r1045 = Width(e107);
    const float t1046 = out[0] + (std::round(float(r1045) * 32.25f) + float(r1044 + r1043));
    const int32_t r1047 = Top(e107);
    const int32_t r1048 = Height(e107);
    SetPosition(e112, t1046, out[1] + (std::round(float(r1048) * -20.25f) + float(r1047)), 0.0f);

    // 113: InventoryIcon
    Offsets(menu, 113, 0, 0, out);
    const uint64_t e113 = Text(menu, 113, 0, 0, 18, 0);
    page[0][113] = e113;
    AddChild(e106, e113);
    SetSize(e113, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1053 = Left(e107);
    const int32_t r1054 = Width(e107);
    const int32_t r1055 = Width(e107);
    const float t1056 = out[0] + (std::round(float(r1055) * 33.5f) + float(r1054 + r1053));
    const int32_t r1057 = Width(e107);
    const int32_t r1058 = Width(e113);
    const int32_t r1059 = Top(e107);
    const int32_t r1060 = Height(e107);
    const int32_t r1061 = Height(e107);
    const float t1062 = out[1] + (std::round(float(r1059) - std::round(float(r1060) * 18.75f)) + std::round(float(r1061) * -0.75f));
    const int32_t r1063 = Height(e107);
    const int32_t r1064 = Height(e113);
    SetPosition(e113, t1056 + std::round((std::round(float(r1057) * 18.5f) * 0.5f) - (float(r1058) * 0.5f)), t1062 + std::round((std::round(float(r1063) * 18.75f) * 0.5f) - (float(r1064) * 0.5f)), 0.0f);

    // 114: StoreButtonGroup
    Offsets(menu, 114, 0, 0, out);
    const uint64_t e114 = Container(menu, arg);
    page[0][114] = e114;
    AddChild(root, e114);
    SetPosition(e114, out[0], out[1], 0.0f);

    // 115: AnchorObjectc1
    Offsets(menu, 115, 0, 0, out);
    const uint64_t e115 = Graphic(menu, At(0x3687a8) /* "BSE_GENR_ANCHOR" */, 0);
    page[0][115] = e115;
    AddChild(e114, e115);
    SetSize(e115, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1072 = Width(e115);
    const float t1073 = out[0] + (std::round(std::round(menu_width) - float(r1072)) + std::round(menu_width * 0.0f));
    const int32_t r1074 = Height(e115);
    SetPosition(e115, t1073, out[1] + (std::round(std::round(menu_height) - float(r1074)) + std::round(menu_height * 0.0f)), 0.0f);
    Ref<uint8_t>(e115 + 0xcd) = 0;
    SetShown(e115, 0);

    // 116: StoreButtonBase
    Offsets(menu, 116, 0, 0, out);
    const uint64_t e116 = Container(menu, arg);
    page[0][116] = e116;
    SetPosition(e116, out[0], out[1], 0.0f);

    // 117: StoreButtonBaseL
    Offsets(menu, 117, 0, 0, out);
    const uint64_t e117 = Text(menu, 117, 0, 0, 18, 0);
    page[0][117] = e117;
    AddChild(e116, e117);
    SetSize(e117, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1082 = Width(e115);
    const float t1083 = out[0] + std::round(float(r1082) * 0.0f);
    const int32_t r1084 = Width(e115);
    const int32_t r1085 = Width(e117);
    const int32_t r1086 = Height(e115);
    const float t1087 = out[1] + std::round(float(r1086) * 0.0f);
    const int32_t r1088 = Height(e115);
    const int32_t r1089 = Height(e117);
    SetPosition(e117, t1083 + std::round((std::round(float(r1084) * 20.75f) * 0.5f) - (float(r1085) * 0.5f)), t1087 + std::round((std::round(float(r1088) * 20.75f) * 0.5f) - (float(r1089) * 0.5f)), 0.0f);

    // 118: StoreButtonHighlight
    Offsets(menu, 118, 0, 0, out);
    const uint64_t e118 = Container(menu, arg);
    page[0][118] = e118;
    SetPosition(e118, out[0], out[1], 0.0f);

    // 119: StoreButtonBaseLHL
    Offsets(menu, 119, 0, 0, out);
    const uint64_t e119 = Text(menu, 119, 0, 0, 18, 0);
    page[0][119] = e119;
    AddChild(e118, e119);
    SetSize(e119, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1096 = Width(e115);
    const float t1097 = out[0] + std::round(float(r1096) * 0.0f);
    const int32_t r1098 = Width(e115);
    const int32_t r1099 = Width(e119);
    const int32_t r1100 = Height(e115);
    const float t1101 = out[1] + std::round(float(r1100) * 0.0f);
    const int32_t r1102 = Height(e115);
    const int32_t r1103 = Height(e119);
    SetPosition(e119, t1097 + std::round((std::round(float(r1098) * 20.75f) * 0.5f) - (float(r1099) * 0.5f)), t1101 + std::round((std::round(float(r1102) * 20.75f) * 0.5f) - (float(r1103) * 0.5f)), 0.0f);

    // 120: StoreButton
    Offsets(menu, 120, 0, 0, out);
    const int32_t r1106 = Width(e115);
    const int32_t r1107 = Height(e115);
    const uint64_t e120 = TouchArea(menu, arg, 0xaa2e, std::round(float(r1106) * 20.75f), std::round(float(r1107) * 20.75f));
    Ref<uint64_t>(e120 + 0x138) = e116;
    Ref<uint64_t>(e120 + 0x140) = e118;
    page[0][120] = e120;
    AddChild(e114, e120);
    SetSize(e120, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1110 = Left(e115);
    const int32_t r1111 = Width(e120);
    const int32_t r1112 = Width(e115);
    const float t1113 = out[0] + (std::round(float(r1112) * -0.75f) + float(r1110 - r1111));
    const int32_t r1114 = Top(e115);
    const int32_t r1115 = Height(e115);
    SetPosition(e120, t1113, out[1] + (std::round(float(r1115) * -20.25f) + float(r1114)), 0.0f);

    // 121: StoreIcon
    Offsets(menu, 121, 0, 0, out);
    const uint64_t e121 = Text(menu, 121, 0, 0, 18, 0);
    page[0][121] = e121;
    AddChild(e114, e121);
    SetSize(e121, out[4] + 1.0f, out[5] + 1.0f);
    const int32_t r1120 = Left(e115);
    const int32_t r1121 = Width(e115);
    const int32_t r1122 = Width(e115);
    const float t1123 = out[0] + (std::round(float(r1120) - std::round(float(r1121) * 18.5f)) + std::round(float(r1122) * -1.75f));
    const int32_t r1124 = Width(e115);
    const int32_t r1125 = Width(e121);
    const int32_t r1126 = Top(e115);
    const int32_t r1127 = Height(e115);
    const int32_t r1128 = Height(e115);
    const float t1129 = out[1] + (std::round(float(r1126) - std::round(float(r1127) * 18.75f)) + std::round(float(r1128) * -0.75f));
    const int32_t r1130 = Height(e115);
    const int32_t r1131 = Height(e121);
    SetPosition(e121, t1123 + std::round((std::round(float(r1124) * 18.5f) * 0.5f) - (float(r1125) * 0.5f)), t1129 + std::round((std::round(float(r1130) * 18.75f) * 0.5f) - (float(r1131) * 0.5f)), 0.0f);
  }

  // 122: GetHelp
  Offsets(menu, 122, 0, 0, out);
  const uint64_t e122 = Container(menu, arg);
  page[0][122] = e122;
  AddChild(root, e122);
  SetPosition(e122, out[0], out[1], 0.0f);

  // 123: GetHelpButtonBase
  Offsets(menu, 123, 0, 0, out);
  const uint64_t e123 = Container(menu, arg);
  page[0][123] = e123;
  SetPosition(e123, out[0], out[1], 0.0f);

  // 124: GetHelpContentBase
  Offsets(menu, 124, 0, 0, out);
  const int32_t r1153 = Width(e1);
  const float t1154 = out[2] + std::round(float(r1153) * 37.75f);
  const int32_t r1155 = Height(e1);
  const uint64_t e124 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t1154, out[3] + std::round(float(r1155) * 7.75f));
  page[0][124] = e124;
  AddChild(e123, e124);
  SetSize(e124, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1158 = Width(e1);
  const float t1159 = out[0] + std::round(float(r1158) * 2.25f);
  const int32_t r1160 = Height(e1);
  SetPosition(e124, t1159, out[1] + std::round(float(r1160) * 3.0f), 0.0f);

  // 125: GetHelpBaseBR
  Offsets(menu, 125, 0, 0, out);
  const uint64_t e125 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][125] = e125;
  AddChild(e123, e125);
  SetSize(e125, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1165 = Width(e1);
  const float t1166 = out[0] + std::round(float(r1165) * 38.0f);
  const int32_t r1167 = Height(e1);
  SetPosition(e125, t1166, out[1] + std::round(float(r1167) * 10.75f), 0.0f);
  FlipBoth(e125);
  SetColour(e125, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 126: GetHelpBaseBL
  Offsets(menu, 126, 0, 0, out);
  const uint64_t e126 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][126] = e126;
  AddChild(e123, e126);
  SetSize(e126, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1174 = Width(e1);
  const float t1175 = out[0] + std::round(float(r1174) * 2.25f);
  const int32_t r1176 = Height(e1);
  SetPosition(e126, t1175, out[1] + std::round(float(r1176) * 10.75f), 0.0f);
  FlipDown(e126);
  SetColour(e126, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 127: GetHelpBaseBMid
  Offsets(menu, 127, 0, 0, out);
  const int32_t r1181 = Width(e1);
  const float t1182 = out[2] + std::round(float(r1181) * 33.75f);
  const int32_t r1183 = Height(e1);
  const uint64_t e127 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t1182, out[3] + std::round(float(r1183) + float(r1183)));
  page[0][127] = e127;
  AddChild(e123, e127);
  SetSize(e127, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1186 = Width(e1);
  const float t1187 = out[0] + std::round(float(r1186) * 4.25f);
  const int32_t r1188 = Height(e1);
  SetPosition(e127, t1187, out[1] + std::round(float(r1188) * 10.75f), 0.0f);

  // 128: GetHelpBaseTMid
  Offsets(menu, 128, 0, 0, out);
  const int32_t r1191 = Width(e1);
  const float t1192 = out[2] + std::round(float(r1191) * 33.75f);
  const int32_t r1193 = Height(e1);
  const uint64_t e128 = Rect(menu, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))), t1192, out[3] + std::round(float(r1193) + float(r1193)));
  page[0][128] = e128;
  AddChild(e123, e128);
  SetSize(e128, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1196 = Width(e1);
  const float t1197 = out[0] + std::round(float(r1196) * 4.25f);
  const int32_t r1198 = Height(e1);
  SetPosition(e128, t1197, out[1] + float(r1198), 0.0f);

  // 129: GetHelpBaseTR
  Offsets(menu, 129, 0, 0, out);
  const uint64_t e129 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][129] = e129;
  AddChild(e123, e129);
  SetSize(e129, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1203 = Width(e1);
  const float t1204 = out[0] + std::round(float(r1203) * 38.0f);
  const int32_t r1205 = Height(e1);
  SetPosition(e129, t1204, out[1] + float(r1205), 0.0f);
  FlipAcross(e129);
  SetColour(e129, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 130: GetHelpBaseTL
  Offsets(menu, 130, 0, 0, out);
  const uint64_t e130 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][130] = e130;
  AddChild(e123, e130);
  SetSize(e130, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1212 = Width(e1);
  const float t1213 = out[0] + std::round(float(r1212) * 2.25f);
  const int32_t r1214 = Height(e1);
  SetPosition(e130, t1213, out[1] + float(r1214), 0.0f);
  SetColour(e130, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688))));

  // 131: GetHelpBase
  Offsets(menu, 131, 0, 0, out);
  const uint64_t e131 = Text(menu, 131, 0, 0, 0, 0);
  page[0][131] = e131;
  AddChild(e123, e131);
  SetSize(e131, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1220 = Width(e1);
  const float t1221 = out[0] + std::round(float(r1220) * 4.25f);
  const int32_t r1222 = Height(e1);
  SetPosition(e131, t1221, out[1] + std::round(float(r1222) * 2.5f), 0.0f);
  SetColour(e131, 0xffffff33);

  // 132: GetHelpIcon
  Offsets(menu, 132, 0, 0, out);
  const uint64_t e132 = Text(menu, 132, 0, 0, 0, 0);
  page[0][132] = e132;
  AddChild(e123, e132);
  SetSize(e132, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1228 = Width(e1);
  const float t1229 = out[0] + std::round(float(r1228) * 6.5f);
  const int32_t r1230 = Height(e1);
  SetPosition(e132, t1229, out[1] + std::round(float(r1230) * 4.25f), 0.0f);
  SetColour(e132, 0xffd51aff);

  // 133: GetHelpText
  Offsets(menu, 133, 0, 0, out);
  const int32_t r1234 = Width(e1);
  const float t1235 = out[2] + std::round(float(r1234) * 26.0f);
  const int32_t r1236 = Height(e1);
  const uint64_t e133 = Button(menu, 133, 0, 0, 0, t1235, out[3] + std::round(float(r1236) * 6.0f));
  page[0][133] = e133;
  AddChild(e123, e133);
  const int32_t r1238 = Width(e1);
  const float t1239 = out[0] + std::round(float(r1238) * 14.75f);
  const int32_t r1240 = Height(e1);
  SetPosition(e133, t1239, out[1] + std::round(float(r1240) * 9.25f), 0.0f);
  SetColour(e133, 0xffffffff);

  // 134: GetHelpButtonHighlight
  Offsets(menu, 134, 0, 0, out);
  const uint64_t e134 = Container(menu, arg);
  page[0][134] = e134;
  SetPosition(e134, out[0], out[1], 0.0f);

  // 135: GetHelpContentBaseHL
  Offsets(menu, 135, 0, 0, out);
  const int32_t r1246 = Width(e1);
  const float t1247 = out[2] + std::round(float(r1246) * 37.75f);
  const int32_t r1248 = Height(e1);
  const uint64_t e135 = Rect(menu, 0xffffffff, t1247, out[3] + std::round(float(r1248) * 7.75f));
  page[0][135] = e135;
  AddChild(e134, e135);
  SetSize(e135, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1251 = Width(e1);
  const float t1252 = out[0] + std::round(float(r1251) * 2.25f);
  const int32_t r1253 = Height(e1);
  SetPosition(e135, t1252, out[1] + std::round(float(r1253) * 3.0f), 0.0f);

  // 136: GetHelpBaseBRHL
  Offsets(menu, 136, 0, 0, out);
  const uint64_t e136 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][136] = e136;
  AddChild(e134, e136);
  SetSize(e136, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1258 = Width(e1);
  const float t1259 = out[0] + std::round(float(r1258) * 38.0f);
  const int32_t r1260 = Height(e1);
  SetPosition(e136, t1259, out[1] + std::round(float(r1260) * 10.75f), 0.0f);
  FlipBoth(e136);
  SetColour(e136, 0xffffffff);

  // 137: GetHelpBaseBLHL
  Offsets(menu, 137, 0, 0, out);
  const uint64_t e137 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][137] = e137;
  AddChild(e134, e137);
  SetSize(e137, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1267 = Width(e1);
  const float t1268 = out[0] + std::round(float(r1267) * 2.25f);
  const int32_t r1269 = Height(e1);
  SetPosition(e137, t1268, out[1] + std::round(float(r1269) * 10.75f), 0.0f);
  FlipDown(e137);
  SetColour(e137, 0xffffffff);

  // 138: GetHelpBaseBMidHL
  Offsets(menu, 138, 0, 0, out);
  const int32_t r1274 = Width(e1);
  const float t1275 = out[2] + std::round(float(r1274) * 33.75f);
  const int32_t r1276 = Height(e1);
  const uint64_t e138 = Rect(menu, 0xffffffff, t1275, out[3] + std::round(float(r1276) + float(r1276)));
  page[0][138] = e138;
  AddChild(e134, e138);
  SetSize(e138, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1279 = Width(e1);
  const float t1280 = out[0] + std::round(float(r1279) * 4.25f);
  const int32_t r1281 = Height(e1);
  SetPosition(e138, t1280, out[1] + std::round(float(r1281) * 10.75f), 0.0f);

  // 139: GetHelpBaseTMidHL
  Offsets(menu, 139, 0, 0, out);
  const int32_t r1284 = Width(e1);
  const float t1285 = out[2] + std::round(float(r1284) * 33.75f);
  const int32_t r1286 = Height(e1);
  const uint64_t e139 = Rect(menu, 0xffffffff, t1285, out[3] + std::round(float(r1286) + float(r1286)));
  page[0][139] = e139;
  AddChild(e134, e139);
  SetSize(e139, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1289 = Width(e1);
  const float t1290 = out[0] + std::round(float(r1289) * 4.25f);
  const int32_t r1291 = Height(e1);
  SetPosition(e139, t1290, out[1] + float(r1291), 0.0f);

  // 140: GetHelpBaseTRHL
  Offsets(menu, 140, 0, 0, out);
  const uint64_t e140 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][140] = e140;
  AddChild(e134, e140);
  SetSize(e140, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1296 = Width(e1);
  const float t1297 = out[0] + std::round(float(r1296) * 38.0f);
  const int32_t r1298 = Height(e1);
  SetPosition(e140, t1297, out[1] + float(r1298), 0.0f);
  FlipAcross(e140);
  SetColour(e140, 0xffffffff);

  // 141: GetHelpBaseTLHL
  Offsets(menu, 141, 0, 0, out);
  const uint64_t e141 = Graphic(menu, At(0x3c627d) /* "BSE_GENR_MENUCORNER_L_TOP" */, 0);
  page[0][141] = e141;
  AddChild(e134, e141);
  SetSize(e141, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1305 = Width(e1);
  const float t1306 = out[0] + std::round(float(r1305) * 2.25f);
  const int32_t r1307 = Height(e1);
  SetPosition(e141, t1306, out[1] + float(r1307), 0.0f);
  SetColour(e141, 0xffffffff);

  // 142: GetHelpBaseHL
  Offsets(menu, 142, 0, 0, out);
  const uint64_t e142 = Text(menu, 142, 0, 0, 0, 0);
  page[0][142] = e142;
  AddChild(e134, e142);
  SetSize(e142, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1313 = Width(e1);
  const float t1314 = out[0] + std::round(float(r1313) * 4.25f);
  const int32_t r1315 = Height(e1);
  SetPosition(e142, t1314, out[1] + std::round(float(r1315) * 2.5f), 0.0f);
  SetColour(e142, 0xffffffff);

  // 143: GetHelpIconHL
  Offsets(menu, 143, 0, 0, out);
  const uint64_t e143 = Text(menu, 143, 0, 0, 0, 0);
  page[0][143] = e143;
  AddChild(e134, e143);
  SetSize(e143, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1321 = Width(e1);
  const float t1322 = out[0] + std::round(float(r1321) * 6.5f);
  const int32_t r1323 = Height(e1);
  SetPosition(e143, t1322, out[1] + std::round(float(r1323) * 4.25f), 0.0f);
  SetColour(e143, Ref<uint32_t>(Ref<uint64_t>(At(0x1abeb08))));

  // 144: GetHelpTextHL
  Offsets(menu, 144, 0, 0, out);
  const int32_t r1327 = Width(e1);
  const float t1328 = out[2] + std::round(float(r1327) * 26.0f);
  const int32_t r1329 = Height(e1);
  const uint64_t e144 = Button(menu, 144, 0, 0, 0, t1328, out[3] + std::round(float(r1329) * 6.0f));
  page[0][144] = e144;
  AddChild(e134, e144);
  const int32_t r1331 = Width(e1);
  const float t1332 = out[0] + std::round(float(r1331) * 14.75f);
  const int32_t r1333 = Height(e1);
  SetPosition(e144, t1332, out[1] + std::round(float(r1333) * 9.25f), 0.0f);
  SetColour(e144, 255);

  // 145: GetHelpButton
  Offsets(menu, 145, 0, 0, out);
  const int32_t r1337 = Width(e1);
  const int32_t r1338 = Height(e1);
  const uint64_t e145 = TouchArea(menu, arg, 0x7ebe, std::round(float(r1337) * 41.25f), std::round(float(r1338) * 13.0f));
  Ref<uint64_t>(e145 + 0x138) = e123;
  Ref<uint64_t>(e145 + 0x140) = e134;
  page[0][145] = e145;
  AddChild(e122, e145);
  SetSize(e145, out[4] + 1.0f, out[5] + 1.0f);
  const int32_t r1341 = Left(e1);
  const int32_t r1342 = Width(e1);
  const int32_t r1343 = Width(e1);
  const float t1344 = out[0] + (std::round(float(r1343) * 185.0f) + float(r1342 + r1341));
  const int32_t r1345 = Top(e1);
  const int32_t r1346 = Height(e1);
  SetPosition(e145, t1344, out[1] + (std::round(float(r1346) * -0.5f) + float(r1345)), 0.0f);
  LayoutDone(menu, 0, 0);
