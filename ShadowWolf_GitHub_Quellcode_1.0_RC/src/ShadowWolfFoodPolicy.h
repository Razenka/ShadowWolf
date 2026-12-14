// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string_view>
namespace ShadowWolf::Nutrition {
    // Strict record type/food flag. No species or name blacklist.
    // Known official meat IDs retain their nutrition. External definitions can
    // set the value only when independently classified as meat by a keyword.
    constexpr unsigned MeatFoodPoints(bool alchemyRecord,bool foodFlag,unsigned builtin,unsigned defined,bool meatKeyword,bool raw=false) noexcept {
        if(!alchemyRecord||!foodFlag)return 0;
        if(builtin)return builtin;
        if(!meatKeyword)return 0;
        return defined?defined:raw?10u:6u;
    }
    // Exact semantic keyword EditorIDs, never displayed food names or plugin indices.
    // General raw food is not sufficient evidence of animal food.
    struct FoodEvidence {
        bool meat=false,raw=false;
        constexpr void Observe(std::string_view id) noexcept {
            if(id=="VendorItemFoodRaw")raw=true;
            if(id=="VendorItemFoodMeat_Raw"||id=="OCF_AlchFood_MeatRaw"||
               id=="OCF_AlchFood_FishRaw"||id=="OCF_AlchFood_SeafoodRaw"){
                meat=true;raw=true;
            }else if(id=="VendorItemFoodMeat"||id=="VendorItemMeat"||
                id=="OCF_AlchFood_Meat"||id=="OCF_AlchFood_Fish"||id=="OCF_AlchFood_Seafood"||
                id=="MAG_FoodTypeMeat"||id=="MAG_FoodTypeFish"||id=="MAG_FoodTypeCrab")meat=true;
        }
    };
}
