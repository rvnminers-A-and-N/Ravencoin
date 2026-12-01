// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_CURRENCYUNITS_H
#define RAVEN_QT_CURRENCYUNITS_H

#include <QString>
#include <array>

/** Currency unit definitions: the title, the currency of the price feed, how many of the
 * unit are one of the currency, and how many decimals are shown.
*/
struct CurrencyUnitDetails
{
    const char* Header;
    const char* Ticker;
    float Scalar;
    int Decimals;
};

class CurrencyUnits
{
public:
    static std::array<CurrencyUnitDetails, 5> CurrencyOptions;

    static int count() {
        return CurrencyOptions.size();
    }
};

#endif // RAVEN_QT_CURRENCYUNITS_H
