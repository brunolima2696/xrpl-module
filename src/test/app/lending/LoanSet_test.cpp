#include <test/app/lending/LoanTestBase.h>
#include <test/jtx/Account.h>
#include <test/jtx/Env.h>
#include <test/jtx/TestHelpers.h>
#include <test/jtx/amount.h>
#include <test/jtx/credentials.h>
#include <test/jtx/fee.h>
#include <test/jtx/flags.h>
#include <test/jtx/mpt.h>
#include <test/jtx/multisign.h>
#include <test/jtx/noop.h>
#include <test/jtx/pay.h>
#include <test/jtx/permissioned_domains.h>
#include <test/jtx/trust.h>
#include <test/jtx/utility.h>
#include <test/jtx/vault.h>

#include <xrpl/basics/Number.h>
#include <xrpl/basics/chrono.h>
#include <xrpl/beast/unit_test/suite.h>
#include <xrpl/beast/utility/Zero.h>
#include <xrpl/json/json_value.h>
#include <xrpl/ledger/helpers/LendingHelpers.h>
#include <xrpl/protocol/Feature.h>
#include <xrpl/protocol/Indexes.h>
#include <xrpl/protocol/Issue.h>
#include <xrpl/protocol/LedgerFormats.h>
#include <xrpl/protocol/Protocol.h>
#include <xrpl/protocol/SField.h>
#include <xrpl/protocol/STAmount.h>
#include <xrpl/protocol/SeqProxy.h>
#include <xrpl/protocol/STObject.h>
#include <xrpl/protocol/STTx.h>
#include <xrpl/protocol/TER.h>
#include <xrpl/protocol/TxFlags.h>
#include <xrpl/protocol/Units.h>
#include <xrpl/protocol/XRPAmount.h>
#include <xrpl/tx/transactors/lending/LoanSet.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace xrpl::test {

class LoanSet_test : public LoanTestBase
{
private:
    void
    testLoanSet(FeatureBitset features)
    {
        using namespace jtx;

        Account const issuer{"issuer"};
        Account const lender{"lender"};
        Account const borrower{"borrower"};

        struct CaseArgs
        {
            bool requireAuth = false;
            bool authorizeBorrower = false;
            int initialXRP = 1'000'000;
        };

        auto const testCase = [&, this](
                                  std::function<void(Env&, BrokerInfo const&, MPTTester&)> mptTest,
                                  std::function<void(Env&, BrokerInfo const&)> iouTest,
                                  CaseArgs args = {}) {
            Env env(*this, features);
            env.fund(XRP(args.initialXRP), issuer, lender, borrower);
            env.close();
            if (args.requireAuth)
            {
                env(fset(issuer, asfRequireAuth));
                env.close();
            }

            // We need two different asset types, MPT and IOU. Prepare MPT
            // first
            MPTTester mptt{env, issuer, kMptInitNoFund};

            auto const kNone = LedgerSpecificFlags(0);
            mptt.create({
                .flags =
                    tfMPTCanTransfer | tfMPTCanLock | (args.requireAuth ? tfMPTRequireAuth : kNone),
            });
            env.close();
            PrettyAsset const mptAsset = mptt.issuanceID();
            mptt.authorize({.account = lender});
            mptt.authorize({.account = borrower});
            env.close();
            if (args.requireAuth)
            {
                mptt.authorize({.account = issuer, .holder = lender});
                if (args.authorizeBorrower)
                    mptt.authorize({.account = issuer, .holder = borrower});
                env.close();
            }

            env(pay(issuer, lender, mptAsset(10'000'000)));
            env.close();

            // Prepare IOU
            PrettyAsset const iouAsset = issuer[iouCurrency_];
            env(trust(lender, iouAsset(10'000'000)));
            env(trust(borrower, iouAsset(10'000'000)));
            env.close();
            if (args.requireAuth)
            {
                env(trust(issuer, iouAsset(0), lender, tfSetfAuth));
                env(pay(issuer, lender, iouAsset(10'000'000)));
                if (args.authorizeBorrower)
                {
                    env(trust(issuer, iouAsset(0), borrower, tfSetfAuth));
                    env(pay(issuer, borrower, iouAsset(10'000)));
                }
            }
            else
            {
                env(pay(issuer, lender, iouAsset(10'000'000)));
                env(pay(issuer, borrower, iouAsset(10'000)));
            }
            env.close();

            // Create vaults and loan brokers
            std::array const assets{mptAsset, iouAsset};
            std::vector<BrokerInfo> brokers;
            brokers.reserve(assets.size());
            for (auto const& asset : assets)
            {
                brokers.emplace_back(createVaultAndBroker(env, asset, lender));
            }

            if (mptTest)
                mptTest(env, brokers[0], mptt);
            if (iouTest)
                iouTest(env, brokers[1]);
        };

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("MPT issuer is borrower, issuer submits");
                env(set(issuer, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));

                testcase("MPT issuer is borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(issuer),
                    Sig(sfCounterpartySignature, issuer),
                    Fee(env.current()->fees().base * 5));
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("IOU issuer is borrower, issuer submits");
                env(set(issuer, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));

                testcase("IOU issuer is borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(issuer),
                    Sig(sfCounterpartySignature, issuer),
                    Fee(env.current()->fees().base * 5));
            },
            CaseArgs{.requireAuth = true});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("MPT unauthorized borrower, borrower submits");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});

                testcase("MPT unauthorized borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Sig(sfCounterpartySignature, borrower),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("IOU unauthorized borrower, borrower submits");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});

                testcase("IOU unauthorized borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Sig(sfCounterpartySignature, borrower),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});
            },
            CaseArgs{.requireAuth = true});

        auto const [acctReserve, incReserve] = [this] -> std::pair<int, int> {
            Env const env{*this, testableAmendments()};
            return {
                env.current()->fees().accountReserve(0, 1).drops() / kDropsPerXrp.drops(),
                env.current()->fees().increment.drops() / kDropsPerXrp.drops()};
        }();

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, MPTTester& mptt) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "MPT authorized borrower, borrower submits, borrower has "
                    "no reserve");
                mptt.authorize({.account = borrower, .flags = tfMPTUnauthorize});
                env.close();

                auto const mptoken = keylet::mptoken(mptt.issuanceID(), borrower);
                auto const sleMPT1 = env.le(mptoken);
                BEAST_EXPECT(sleMPT1 == nullptr);

                // Burn some XRP
                env(noop(borrower), Fee(XRP((acctReserve * 2) + (incReserve * 2))));
                env.close();

                // Cannot create loan, not enough reserve to create MPToken
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecINSUFFICIENT_RESERVE});
                env.close();

                // Can create loan now, will implicitly create MPToken
                env(pay(issuer, borrower, XRP(incReserve)));
                env.close();
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
                env.close();

                auto const sleMPT2 = env.le(mptoken);
                BEAST_EXPECT(sleMPT2 != nullptr);
            },
            {},
            CaseArgs{.initialXRP = (acctReserve * 2) + (incReserve * 8) + 1});

        testCase(
            {},
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "IOU authorized borrower, borrower submits, borrower has "
                    "no reserve");
                // Remove trust line from borrower to issuer
                env.trust(broker.asset(0), borrower);
                env.close();

                env(pay(borrower, issuer, broker.asset(10'000)));
                env.close();
                auto const trustline = keylet::trustLine(borrower, broker.asset.raw().get<Issue>());
                auto const sleLine1 = env.le(trustline);
                BEAST_EXPECT(sleLine1 == nullptr);

                // Burn some XRP
                env(noop(borrower), Fee(XRP((acctReserve * 2) + (incReserve * 2))));
                env.close();

                // Cannot create loan, not enough reserve to create trust line
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_LINE_INSUF_RESERVE});
                env.close();

                // Can create loan now, will implicitly create trust line
                env(pay(issuer, borrower, XRP(incReserve)));
                env.close();
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
                env.close();

                auto const sleLine2 = env.le(trustline);
                BEAST_EXPECT(sleLine2 != nullptr);
            },
            CaseArgs{.initialXRP = (acctReserve * 2) + (incReserve * 8) + 1});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, MPTTester& mptt) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "MPT authorized borrower, borrower submits, lender has "
                    "no reserve");
                auto const mptoken = keylet::mptoken(mptt.issuanceID(), lender);
                auto const sleMPT1 = env.le(mptoken);
                BEAST_EXPECT(sleMPT1 != nullptr);

                env(pay(lender, issuer, broker.asset(sleMPT1->at(sfMPTAmount))));
                env.close();

                mptt.authorize({.account = lender, .flags = tfMPTUnauthorize});
                env.close();

                auto const sleMPT2 = env.le(mptoken);
                BEAST_EXPECT(sleMPT2 == nullptr);

                // Burn some XRP
                env(noop(lender), Fee(XRP(incReserve)));
                env.close();

                // Cannot create loan, not enough reserve to create MPToken
                env(set(borrower, broker.brokerID, principalRequest),
                    kLoanOriginationFee(broker.asset(1).value()),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecINSUFFICIENT_RESERVE});
                env.close();

                // Can create loan now, will implicitly create MPToken
                env(pay(issuer, lender, XRP(incReserve)));
                env.close();
                env(set(borrower, broker.brokerID, principalRequest),
                    kLoanOriginationFee(broker.asset(1).value()),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
                env.close();

                auto const sleMPT3 = env.le(mptoken);
                BEAST_EXPECT(sleMPT3 != nullptr);
            },
            {},
            CaseArgs{.initialXRP = (acctReserve * 2) + (incReserve * 8) + 1});

        testCase(
            {},
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "IOU authorized borrower, borrower submits, lender has no "
                    "reserve");
                // Remove trust line from lender to issuer
                env.trust(broker.asset(0), lender);
                env.close();

                auto const trustline = keylet::trustLine(lender, broker.asset.raw().get<Issue>());
                auto const sleLine1 = env.le(trustline);
                BEAST_EXPECT(sleLine1 != nullptr);

                env(pay(lender, issuer, broker.asset(abs(sleLine1->at(sfBalance).value()))));
                env.close();
                auto const sleLine2 = env.le(trustline);
                BEAST_EXPECT(sleLine2 == nullptr);

                // Burn some XRP
                env(noop(lender), Fee(XRP(incReserve)));
                env.close();

                // Cannot create loan, not enough reserve to create trust line
                env(set(borrower, broker.brokerID, principalRequest),
                    kLoanOriginationFee(broker.asset(1).value()),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_LINE_INSUF_RESERVE});
                env.close();

                // Can create loan now, will implicitly create trust line
                env(pay(issuer, lender, XRP(incReserve)));
                env.close();
                env(set(borrower, broker.brokerID, principalRequest),
                    kLoanOriginationFee(broker.asset(1).value()),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
                env.close();

                auto const sleLine3 = env.le(trustline);
                BEAST_EXPECT(sleLine3 != nullptr);
            },
            CaseArgs{.initialXRP = (acctReserve * 2) + (incReserve * 8) + 1});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, MPTTester& mptt) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("MPT authorized borrower, unauthorized lender");
                auto const mptoken = keylet::mptoken(mptt.issuanceID(), lender);
                auto const sleMPT1 = env.le(mptoken);
                BEAST_EXPECT(sleMPT1 != nullptr);

                env(pay(lender, issuer, broker.asset(sleMPT1->at(sfMPTAmount))));
                env.close();

                mptt.authorize({.account = lender, .flags = tfMPTUnauthorize});
                env.close();

                auto const sleMPT2 = env.le(mptoken);
                BEAST_EXPECT(sleMPT2 == nullptr);

                // Cannot create loan, lender not authorized to receive fee
                env(set(borrower, broker.brokerID, principalRequest),
                    kLoanOriginationFee(broker.asset(1).value()),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});
                env.close();

                // Cannot create loan, even without an origination fee
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter{tecNO_AUTH});
                env.close();

                // No MPToken for lender - no authorization and no payment
                auto const sleMPT3 = env.le(mptoken);
                BEAST_EXPECT(sleMPT3 == nullptr);
            },
            {},
            CaseArgs{.requireAuth = true, .authorizeBorrower = true});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("MPT authorized borrower, borrower submits");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("IOU authorized borrower, borrower submits");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5));
            },
            CaseArgs{.requireAuth = true, .authorizeBorrower = true});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("MPT authorized borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Sig(sfCounterpartySignature, borrower),
                    Fee(env.current()->fees().base * 5));
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();

                testcase("IOU authorized borrower, lender submits");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Sig(sfCounterpartySignature, borrower),
                    Fee(env.current()->fees().base * 5));
            },
            CaseArgs{.requireAuth = true, .authorizeBorrower = true});

        jtx::Account const alice{"alice"};
        jtx::Account const bella{"bella"};
        auto const msigSetup = [&](Env& env, Account const& account) {
            json::Value const tx1 = signers(account, 2, {{alice, 1}, {bella, 1}});
            env(tx1);
            env.close();
        };

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                msigSetup(env, lender);
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "MPT authorized borrower, borrower submits, lender "
                    "multisign");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Msig(sfCounterpartySignature, alice, bella),
                    Fee(env.current()->fees().base * 5));
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                msigSetup(env, lender);
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "IOU authorized borrower, borrower submits, lender "
                    "multisign");
                env(set(borrower, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    Msig(sfCounterpartySignature, alice, bella),
                    Fee(env.current()->fees().base * 5));
            },
            CaseArgs{.requireAuth = true, .authorizeBorrower = true});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                msigSetup(env, borrower);
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "MPT authorized borrower, lender submits, borrower "
                    "multisign");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Msig(sfCounterpartySignature, alice, bella),
                    Fee(env.current()->fees().base * 5));
            },
            [&, this](Env& env, BrokerInfo const& broker) {
                using namespace loan;
                msigSetup(env, borrower);
                Number const principalRequest = broker.asset(1'000).value();

                testcase(
                    "IOU authorized borrower, lender submits, borrower "
                    "multisign");
                env(set(lender, broker.brokerID, principalRequest),
                    kCounterparty(borrower),
                    Msig(sfCounterpartySignature, alice, bella),
                    Fee(env.current()->fees().base * 5));
            },
            CaseArgs{.requireAuth = true, .authorizeBorrower = true});

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();
                Vault const vault{env};
                auto tx = vault.set({.owner = lender, .id = broker.vaultID});
                tx[sfAssetsMaximum] = BrokerParameters::defaults().vaultDeposit;
                env(tx);
                env.close();

                testcase("Vault at maximum value");
                env(set(issuer, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    kInterestRate(TenthBips32(10'000)),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter(tecLIMIT_EXCEEDED));
            },
            nullptr);

        testCase(
            [&, this](Env& env, BrokerInfo const& broker, auto&) {
                using namespace loan;
                Number const principalRequest = broker.asset(1'000).value();
                Vault const vault{env};
                auto tx = vault.set({.owner = lender, .id = broker.vaultID});
                tx[sfAssetsMaximum] =
                    BrokerParameters::defaults().vaultDeposit + broker.asset(1).number();
                env(tx);
                env.close();

                testcase("Vault maximum value exceeded");
                env(set(issuer, broker.brokerID, principalRequest),
                    kCounterparty(lender),
                    kInterestRate(TenthBips32(100'000)),
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    kPaymentTotal(2),
                    kPaymentInterval(3600 * 24),
                    Ter(tecLIMIT_EXCEEDED));
            },
            nullptr);
    }

    void
    testLoanSetOriginationFeeTwoMptCreates(FeatureBitset features)
    {
        using namespace jtx;
        using namespace loan;

        bool const fix340Enabled = features[fixCleanup3_4_0];
        testcase << "LoanSet: borrower and broker owner missing MPToken"
                 << (fix340Enabled ? "" : " pre-fixCleanup3_4_0");

        Account const issuer{"issuer"};
        Account const lender{"lender"};
        Account const borrower{"borrower"};

        Env env(*this, features);
        env.fund(XRP(1'000'000), issuer, lender, borrower);
        env.close();

        MPTTester mptt{env, issuer, kMptInitNoFund};
        mptt.create({.flags = tfMPTCanTransfer | tfMPTCanLock});
        env.close();
        PrettyAsset const asset = mptt.issuanceID();
        mptt.authorize({.account = lender});
        mptt.authorize({.account = borrower});
        env.close();

        env(pay(issuer, lender, asset(10'000'000)));
        env.close();

        auto const broker = createVaultAndBroker(env, asset, lender);

        // Delete borrower's asset MPToken.
        mptt.authorize({.account = borrower, .flags = tfMPTUnauthorize});
        env.close();

        // Pay out and delete the broker owner's asset MPToken.
        auto const lenderMPToken = keylet::mptoken(mptt.issuanceID(), lender);
        auto const sleLenderMPT = env.le(lenderMPToken);
        if (!BEAST_EXPECT(sleLenderMPT))
            return;
        env(pay(lender, issuer, asset(sleLenderMPT->at(sfMPTAmount))));
        env.close();
        mptt.authorize({.account = lender, .flags = tfMPTUnauthorize});
        env.close();

        auto const borrowerMPToken = keylet::mptoken(mptt.issuanceID(), borrower);
        auto const brokerKeylet = keylet::loanBroker(broker.brokerID);
        auto const sleBrokerBefore = env.le(brokerKeylet);
        if (!BEAST_EXPECT(sleBrokerBefore))
            return;
        auto const loanSequence = sleBrokerBefore->at(sfLoanSequence);
        auto const debtTotalBefore = sleBrokerBefore->at(sfDebtTotal);
        auto const loanKeylet = keylet::loan(broker.brokerID, SeqProxy::rawSequence(loanSequence));

        auto const sleVaultBefore = env.le(keylet::vault(broker.vaultID));
        if (!BEAST_EXPECT(sleVaultBefore))
            return;
        auto const assetsAvailableBefore = sleVaultBefore->at(sfAssetsAvailable);

        env(set(borrower, broker.brokerID, asset(1'000).value()),
            kLoanOriginationFee(asset(1).value()),
            kCounterparty(lender),
            Sig(sfCounterpartySignature, lender),
            Fee(env.current()->fees().base * 5),
            Ter{fix340Enabled ? TER{tesSUCCESS} : TER{tecINVARIANT_FAILED}});
        env.close();

        auto const sleBorrowerAfter = env.le(borrowerMPToken);
        auto const sleLenderAfter = env.le(lenderMPToken);
        auto const sleLoanAfter = env.le(loanKeylet);
        auto const sleBrokerAfter = env.le(brokerKeylet);
        auto const sleVaultAfter = env.le(keylet::vault(broker.vaultID));
        if (!BEAST_EXPECT(sleVaultAfter))
            return;
        if (fix340Enabled)
        {
            if (!BEAST_EXPECT(sleBorrowerAfter && sleLenderAfter && sleLoanAfter && sleBrokerAfter))
                return;
            BEAST_EXPECT(sleBorrowerAfter->at(sfMPTAmount) == 999);
            BEAST_EXPECT(sleLenderAfter->at(sfMPTAmount) == 1);
            BEAST_EXPECT(sleLoanAfter->at(sfPrincipalOutstanding) == Number{1'000});
            BEAST_EXPECT(sleBrokerAfter->at(sfLoanSequence) == loanSequence + 1);
            BEAST_EXPECT(
                sleVaultAfter->at(sfAssetsAvailable) == assetsAvailableBefore - Number{1'000});
        }
        else
        {
            // The whole transaction must roll back.
            BEAST_EXPECT(!sleBorrowerAfter);
            BEAST_EXPECT(!sleLenderAfter);
            BEAST_EXPECT(!sleLoanAfter);
            if (!BEAST_EXPECT(sleBrokerAfter))
                return;
            BEAST_EXPECT(sleBrokerAfter->at(sfLoanSequence) == loanSequence);
            BEAST_EXPECT(sleBrokerAfter->at(sfDebtTotal) == debtTotalBefore);
            BEAST_EXPECT(sleVaultAfter->at(sfAssetsAvailable) == assetsAvailableBefore);
        }
    }

    // Regression test: a Legacy Vault's broker DebtTotal must be rounded at
    // the Vault scale captured *before* this origination's AssetsTotal
    // update, not after. Origination credits AssetsTotal with the loan's
    // InterestDue; when AssetsTotal is already at its 16-digit precision
    // limit, adding InterestDue can carry into a new integer digit, which
    // forces the stored value to drop a decimal digit to stay within 16
    // significant digits (e.g. 999999.9999999999 at 10 decimal places plus
    // a positive InterestDue becomes a value with only 9 decimal places).
    // If DebtTotal were rounded at that *new*, coarser scale instead of the
    // scale the Vault had before this transaction, it would disagree with
    // develop by a unit of the old grid. This test deliberately engineers
    // that crossing and checks DebtTotal against the pre-update scale.
    void
    testLegacyDebtTotalRoundsAtPreUpdateVaultScale()
    {
        using namespace jtx;
        using namespace loan;

        testcase("LoanSet: Legacy broker DebtTotal rounds at pre-update Vault scale");

        Account const issuer{"issuer"};
        Account const lender{"lender"};
        Account const borrower{"borrower"};

        // 999999.9999 is just below 1,000,000; an IOU STAmount this close to
        // a power of ten always canonicalizes to a 16-digit mantissa at
        // exponent -10, so adding any positive InterestDue forces
        // AssetsTotal's integer part to grow past 1,000,000 and its stored
        // scale to drop.
        BrokerParameters const brokerParams{
            .vaultDeposit = Number{9'999'999'999LL, -4},
            .debtMax = 0,
            .coverRateMin = TenthBips32{0},
            .managementFeeRate = TenthBips16{0},
            .coverRateLiquidation = TenthBips32{0},
        };
        LoanParameters const loanParams{
            .account = borrower,
            .counter = lender,
            .principalRequest = Number{1'000},
            .interest = TenthBips32{percentageToTenthBips(10)},
            .payTotal = std::uint32_t{1},
            .payInterval = std::uint32_t{30 * 24 * 60 * 60},
        };

        Env env{*this, all_};

        auto const assetsTotalBefore = brokerParams.vaultDeposit;
        auto const scaleBefore = scale(assetsTotalBefore, Asset{issuer["IOU"]});
        // scale() returns the STAmount exponent, which is negative for a
        // fractional value; -10 means 10 digits after the decimal point.
        BEAST_EXPECT(scaleBefore == -10);

        auto loanResult =
            createLoan(env, AssetType::IOU, brokerParams, loanParams, issuer, lender, borrower);
        if (!BEAST_EXPECT(loanResult.has_value()) || !loanResult)
            return;
        auto const& [broker, loanKeylet, pseudoAcct] = *loanResult;

        auto const vaultSle = env.le(broker.vaultKeylet());
        auto const brokerSle = env.le(broker.brokerKeylet());
        auto const loanSle = env.le(loanKeylet);
        if (!BEAST_EXPECT(vaultSle && brokerSle && loanSle))
            return;

        Number const assetsTotalAfter = vaultSle->at(sfAssetsTotal);
        auto const scaleAfter = scale(assetsTotalAfter, broker.asset.raw());
        // The crossing actually happened: AssetsTotal's stored scale got
        // coarser (its exponent moved toward zero, e.g. -10 -> -9), which is
        // the precondition for this regression to be meaningful.
        BEAST_EXPECT(assetsTotalAfter > Number{1'000'000});
        BEAST_EXPECT(scaleAfter > scaleBefore);

        // sfTotalValueOutstanding is stored at full precision (it is not
        // rounded to the vault's asset scale), so it carries the exact
        // interestDue the production code added to AssetsTotal -- unlike
        // reading AssetsTotal back and subtracting, which would already have
        // lost precision to the very rounding this test is checking.
        Number const totalValueOutstanding = loanSle->at(sfTotalValueOutstanding);
        Number const debtTotalDelta = totalValueOutstanding;
        BEAST_EXPECT(debtTotalDelta > loanParams.principalRequest);

        Number const expectedAtPreUpdateScale =
            roundToAsset(broker.asset.raw(), debtTotalDelta, scaleBefore);
        Number const wouldBeAtPostUpdateScale =
            roundToAsset(broker.asset.raw(), debtTotalDelta, scaleAfter);

        // The two roundings must actually disagree, or this test would pass
        // even with the bug (reading the scale after the AssetsTotal update)
        // reinstated.
        BEAST_EXPECT(expectedAtPreUpdateScale != wouldBeAtPostUpdateScale);
        BEAST_EXPECT(brokerSle->at(sfDebtTotal) == expectedAtPreUpdateScale);
    }

    // LoanSet in a closed-ended vault — phase gating and maturity bound.
    void
    testLoanSetClosedEnded()
    {
        testcase("LoanSet closed-ended: phase and maturity bound");
        using namespace jtx;
        using namespace loan;
        using D = NetClock::duration;
        using Tp = NetClock::time_point;

        Account const issuer{"issuer"};
        Account const lender{"lender"};
        Account const borrower{"borrower"};

        // Common loan schedule used by the phase-rejection cases below.
        constexpr std::uint32_t kInterval = 3600u * 24u;  // 1 day
        constexpr std::uint32_t kTotal = 2u;

        // featureLendingProtocolV1_1 is excluded from `all_` by convention (see the comment on
        // `all_`), so callers must opt in. Closed-ended vaults are gated on this amendment; without
        // it VaultCreate returns temDISABLED and every follow-on txn sees tecNO_ENTRY.
        auto const withEnv = [&, this](auto&& body) {
            Env env(*this, testableAmendments() | featureLendingProtocolV1_1);
            env.fund(XRP(1'000'000'000), issuer, lender, borrower);
            env.close();
            PrettyAsset const asset{xrpIssue(), 1'000'000};
            body(env, asset);
        };

        auto const setLoan = [&](Env& env, BrokerInfo const& broker, TER expected) {
            env(set(lender, broker.brokerID, broker.asset(100).value()),
                kCounterparty(borrower),
                Sig(sfCounterpartySignature, borrower),
                Fee(env.current()->fees().base * 5),
                kPaymentTotal(kTotal),
                kPaymentInterval(kInterval),
                Ter(expected));
            env.close();
        };

        // 1. Rejected during Subscription: the broker is created in Subscription (skipPhaseAdvance
        // = true), then LoanSet is attempted before advancing past SubscriptionDate.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            auto const broker = createVaultAndBroker(
                env,
                asset,
                lender,
                BrokerParameters{.vaultKind = VaultKind::ClosedEnded, .skipPhaseAdvance = true});
            setLoan(env, broker, tecTOO_SOON);
        });

        // 2. Rejected during Redemption: broker is set up normally (which lands the vault in
        // Investment), then advance the clock past RedemptionDate before attempting LoanSet.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            auto const broker = createVaultAndBroker(
                env, asset, lender, BrokerParameters{.vaultKind = VaultKind::ClosedEnded});
            BEAST_EXPECT(broker.redemptionDate.has_value());
            using D = NetClock::duration;
            using Tp = NetClock::time_point;
            env.close(Tp{D{*broker.redemptionDate + 1}});
            setLoan(env, broker, tecEXPIRED);
        });

        // 3. Accepted during Investment when the schedule comfortably fits before RedemptionDate.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            auto const broker = createVaultAndBroker(
                env, asset, lender, BrokerParameters{.vaultKind = VaultKind::ClosedEnded});
            setLoan(env, broker, tesSUCCESS);
        });

        // 4. Rejected during Investment when the loan's final payment would land fewer than
        // kLoanRedemptionBuffer seconds before RedemptionDate. Use a tight redemptionOffset and a
        // schedule whose final payment is well past that boundary.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            constexpr std::uint32_t kRedemptionOffset = 3u * 24u * 3600u;
            auto const broker = createVaultAndBroker(
                env,
                asset,
                lender,
                BrokerParameters{
                    .vaultKind = VaultKind::ClosedEnded,
                    .redemptionOffset = kRedemptionOffset,
                });
            env(set(lender, broker.brokerID, broker.asset(100).value()),
                kCounterparty(borrower),
                Sig(sfCounterpartySignature, borrower),
                Fee(env.current()->fees().base * 5),
                kPaymentTotal(10u),
                kPaymentInterval(kInterval),
                Ter(tecNO_PERMISSION));
            env.close();
        });

        // 5. Boundary: a finalPayment exactly kLoanRedemptionBuffer seconds before
        // RedemptionDate is accepted; one second later is rejected. Uses payTotal = 1 so
        // finalPayment = startDate + interval.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            auto const broker = createVaultAndBroker(
                env, asset, lender, BrokerParameters{.vaultKind = VaultKind::ClosedEnded});
            BEAST_EXPECT(broker.redemptionDate.has_value());

            auto const startDate = env.now().time_since_epoch().count();
            auto const acceptInterval = *broker.redemptionDate - kLoanRedemptionBuffer - startDate;
            env(set(lender, broker.brokerID, broker.asset(100).value()),
                kCounterparty(borrower),
                Sig(sfCounterpartySignature, borrower),
                Fee(env.current()->fees().base * 5),
                kPaymentTotal(1u),
                kPaymentInterval(acceptInterval),
                Ter(tesSUCCESS));
            env.close();

            auto const rejectInterval = *broker.redemptionDate - (kLoanRedemptionBuffer - 1) -
                env.now().time_since_epoch().count();
            env(set(lender, broker.brokerID, broker.asset(100).value()),
                kCounterparty(borrower),
                Sig(sfCounterpartySignature, borrower),
                Fee(env.current()->fees().base * 5),
                kPaymentTotal(1u),
                kPaymentInterval(rejectInterval),
                Ter(tecNO_PERMISSION));
            env.close();
        });

        // 6. A vault whose Investment window is exactly kMinInvestmentPeriod can originate a
        // minimum-interval, single-payment loan at the start of Investment, and rejects the same
        // schedule once StartDate no longer leaves kLoanRedemptionBuffer before RedemptionDate.
        // Do not pin an unrounded wall-clock instant: Env::close rounds to the close-time
        // resolution. Read env.now() (the same clock LoanSet::preclaim uses) and assert the
        // buffer relationship before each LoanSet.
        withEnv([&](Env& env, PrettyAsset const& asset) {
            auto const broker = createVaultAndBroker(
                env,
                asset,
                lender,
                BrokerParameters{
                    .vaultKind = VaultKind::ClosedEnded,
                    .subscriptionOffset = 300u,
                    .redemptionOffset = kMinInvestmentPeriod,
                    .skipPhaseAdvance = true,
                });
            BEAST_EXPECT(broker.subscriptionDate.has_value());
            BEAST_EXPECT(broker.redemptionDate.has_value());

            auto const red = *broker.redemptionDate;
            auto const startDate = [&] { return env.now().time_since_epoch().count(); };
            auto const minLoan = [&](TER expected) {
                env(set(lender, broker.brokerID, broker.asset(100).value()),
                    kCounterparty(borrower),
                    Sig(sfCounterpartySignature, borrower),
                    Fee(env.current()->fees().base * 5),
                    kPaymentTotal(1u),
                    kPaymentInterval(LoanSet::kMinPaymentInterval),
                    Ter(expected));
                env.close();
            };

            // First Investment ledger: the minimum schedule still clears the buffer.
            env.close(Tp{D{*broker.subscriptionDate + 1}});
            BEAST_EXPECT(startDate() > *broker.subscriptionDate);
            BEAST_EXPECT(startDate() + LoanSet::kMinPaymentInterval + kLoanRedemptionBuffer <= red);
            minLoan(tesSUCCESS);

            // Still Investment, but the minimum schedule no longer clears the buffer.
            while (startDate() + LoanSet::kMinPaymentInterval + kLoanRedemptionBuffer <= red)
                env.close();
            BEAST_EXPECT(startDate() < red);
            minLoan(tecNO_PERMISSION);
        });
    }

    // LoanSet used to call canAddHolding unconditionally, so an existing
    // borrower line still failed with terNO_RIPPLE after the issuer cleared
    // DefaultRipple. After fixCleanup3_4_0, skip that gate when the holding
    // already exists.
    void
    testLoanSetExistingLineAfterIssuerClearsDefaultRipple()
    {
        using namespace jtx;
        using namespace loan;

        auto const run = [this](FeatureBitset features, TER expected) {
            testcase(
                std::string(
                    "LoanSet existing borrower line after issuer "
                    "clears asfDefaultRipple (") +
                (features[fixCleanup3_4_0] ? "post" : "pre") + "-fixCleanup3_4_0)");

            Env env(*this, features);
            Account const issuer{"issuer"};
            Account const lender{"lender"};
            Account const borrower{"borrower"};

            env.fund(XRP(10'000), issuer, lender, borrower);
            env.close();
            env(fset(issuer, asfDefaultRipple));
            env.close();

            PrettyAsset const usd{issuer["USD"]};
            env(trust(lender, usd(10'000'000)));
            env(trust(borrower, usd(10'000'000)));
            env.close();
            env(pay(issuer, lender, usd(2'000'000)));
            env(pay(issuer, borrower, usd(1'000)));
            env.close();
            BEAST_EXPECT(env.le(keylet::trustLine(borrower.id(), usd.raw().get<Issue>())));

            auto const broker = createVaultAndBroker(env, usd, lender);

            env(fclear(issuer, asfDefaultRipple));
            env.close();

            Number const destBefore = env.balance(borrower, usd.raw()).number();
            env(set(borrower, broker.brokerID, usd(100).value()),
                Sig(sfCounterpartySignature, lender),
                Fee(env.current()->fees().base * 2),
                Ter(expected));
            env.close();

            Number const destAfter = env.balance(borrower, usd.raw()).number();
            if (isTesSuccess(expected))
            {
                BEAST_EXPECT(destAfter == destBefore + Number{100});
            }
            else
            {
                BEAST_EXPECT(destAfter == destBefore);
            }
        };

        run(all_ - fixCleanup3_4_0, terNO_RIPPLE);
        run(all_, tesSUCCESS);
    }

    void
    testFixedPrecisionLoanSet()
    {
        using namespace jtx;
        using namespace loan;

        testcase("FixedPrecision LoanSet");

        FeatureBitset const features{
            all_ | featureLendingProtocolV1_1 | featureLendingProtocolV1_2,
        };
        Account const issuer{"issuer"};
        Account const lender{"lender"};
        Account const borrower{"borrower"};
        Env env{*this, features};
        env.fund(XRP(100'000), issuer, lender, borrower);
        env.close();

        PrettyAsset const iou = issuer["IOU"];
        Number const trustLimit{10, 10};
        env(trust(lender, iou(trustLimit)));
        env(trust(borrower, iou(trustLimit)));

        Number const openLimit{9, 9};
        env(pay(issuer, lender, iou(openLimit)));

        Vault const vault{env};
        auto [createTx, vaultKeylet, subscriptionDate] =
            vault.createClosedEnded({.owner = lender, .asset = iou});
        std::uint8_t const vaultScale{6};
        createTx[sfScale] = vaultScale;
        env(createTx);

        Number const principal{100};
        TenthBips32 const interestRate{100'000};
        constexpr std::uint32_t paymentTotal = 2;
        constexpr std::uint32_t paymentInterval = 24 * 60 * 60;
        // The loan's scale mirrors the vault's: 6 fractional digits, expressed
        // as a negative exponent.
        std::int32_t const loanScale{-6};
        auto const properties = computeLoanProperties(
            env.current()->rules(),
            iou.raw(),
            principal,
            interestRate,
            paymentInterval,
            paymentTotal,
            TenthBips16{0},
            loanScale);
        Number const interestDue = properties.loanState.interestDue;
        BEAST_EXPECT(interestDue > beast::kZero);
        BEAST_EXPECT(properties.loanScale == loanScale);

        Number const deposit = openLimit - interestDue;
        env(vault.deposit({.depositor = lender, .id = vaultKeylet.key, .amount = iou(deposit)}));
        vault.closePastSubscription(subscriptionDate);

        auto const brokerKeylet =
            keylet::loanBroker(lender.id(), SeqProxy::rawSequence(env.seq(lender)));
        env(loan_broker::set(lender, vaultKeylet.key));
        env.close();

        auto const fee = Fee(env.current()->fees().base * 2);
        Number const offGrid{1, -7};
        auto const rejectedOffGrid = [&](auto const& field) {
            env(set(borrower, brokerKeylet.key, principal),
                field(offGrid),
                Sig(sfCounterpartySignature, lender),
                fee,
                Ter(tecPRECISION_LOSS));
        };

        env(set(borrower, brokerKeylet.key, offGrid),
            Sig(sfCounterpartySignature, lender),
            fee,
            Ter(tecPRECISION_LOSS));
        rejectedOffGrid(kLoanOriginationFee);
        rejectedOffGrid(kLoanServiceFee);
        rejectedOffGrid(kLatePaymentFee);
        rejectedOffGrid(kClosePaymentFee);

        auto const makeLoan = [&](TER expected) {
            env(set(borrower, brokerKeylet.key, principal),
                kInterestRate(interestRate),
                kPaymentTotal(paymentTotal),
                kPaymentInterval(paymentInterval),
                Sig(sfCounterpartySignature, lender),
                fee,
                Ter(expected));
            env.close();
        };

        makeLoan(tesSUCCESS);
        auto const loanKeylet = keylet::loan(brokerKeylet.key, SeqProxy::rawSequence(1));
        {
            auto const loan = env.le(loanKeylet);
            BEAST_EXPECT(loan);
            if (loan)
            {
                BEAST_EXPECT(loan->at(sfLoanScale) == loanScale);
                BEAST_EXPECT(loan->at(sfPeriodicPayment) == properties.periodicPayment);
            }
        }
        {
            auto const vaultSle = env.le(vaultKeylet);
            BEAST_EXPECT(vaultSle);
            if (vaultSle)
            {
                BEAST_EXPECT(vaultSle->at(sfAssetsTotal) == deposit);
                BEAST_EXPECT(vaultSle->at(sfYieldUnrealized) == interestDue);
            }
        }
        checkFixedPrecisionVaultAssetsDeployed(
            *this, env, vaultKeylet, {brokerKeylet}, {loanKeylet}, "after LoanSet origination");

        // The first LoanSet puts AssetsTotal + YieldUnrealized exactly at the
        // Open-zone ceiling. A second loan's InterestDue is therefore rejected.
        makeLoan(tecLIMIT_EXCEEDED);
    }

    void
    testPrincipalRequestedOutOfRange(FeatureBitset features)
    {
        using namespace jtx;
        using namespace loan;

        bool const withFix = features[fixCleanup3_5_0];
        testcase(
            std::string("LoanSet PrincipalRequested out of range for the asset (") +
            (withFix ? "post" : "pre") + "-fixCleanup3_5_0)");

        Env env(*this, features);
        Account const lender{"lender"};
        Account const borrower{"borrower"};
        env.fund(XRP(10'000'000), lender, borrower);
        env.close();

        PrettyAsset const xrp{xrpIssue(), 1'000'000};
        auto const broker = createVaultAndBroker(env, xrp, lender);

        // Without the fix, the representability check in preclaim throws for
        // XRP above STAmount::kMaxNativeN.
        auto const ownerCount = env.ownerCount(borrower);
        Number const maxXrp{static_cast<std::int64_t>(STAmount::kMaxNativeN)};
        env(set(borrower, broker.brokerID, maxXrp + 1),
            Sig(sfCounterpartySignature, lender),
            Fee(env.current()->fees().base * 2),
            Ter(withFix ? TER{tecPRECISION_LOSS} : TER{tefEXCEPTION}));
        env.close();
        BEAST_EXPECT(env.ownerCount(borrower) == ownerCount);
    }

    void
    testPistisLending()
    {
        using namespace jtx;
        using namespace loan;
        Account const lender{"pistis-lender"};
        Account const borrower{"pistis-borrower"};
        Account const issuer{"pistis-issuer"};
        Account const secondIssuer{"pistis-second-issuer"};
        std::string const type = "PISTIS:CREDIT-ELIG:B:v1";

        // 0 absent; 1 unaccepted; 2 expired (deleted on tecEXPIRED);
        // 3 revoked after signing; 4 wrong issuer; 5 wrong type;
        // 6 depositor only; 7 valid; 8 multiple valid alternatives;
        // 9 deleted domain; 10 VaultID field is not part of LoanSet;
        // 11 expired + valid alternative; 12 reuse in a second Vault.
        std::string const otherType = "PISTIS:OTHER:v1";
        for (bool const brokerSubmits : {false, true})
        {
            for (unsigned scenario = 0; scenario != 13; ++scenario)
            {
                testcase(
                    "Pistis credentials " + std::to_string(scenario) +
                    (brokerSubmits ? " broker submits" : " borrower submits"));
                Env env(*this, all_ | featurePistisLending);
                env.fund(XRP(10'000'000), lender, borrower, issuer, secondIssuer);
                env.close();
                pdomain::Credentials const accepted{{issuer, type}, {secondIssuer, type}};
                env(pdomain::setTx(issuer.id(), accepted));
                auto const domainID = pdomain::getNewDomain(env.meta());
                env.close();
                env(pdomain::setTx(issuer.id(), {{issuer, "PISTIS:DEPOSITOR:v1"}}));
                auto const depositorDomainID = pdomain::getNewDomain(env.meta());
                env.close();
                BrokerParameters params;
                params.vaultFlags = tfVaultPrivate;
                params.depositorDomainID = depositorDomainID;
                params.borrowerDomainID = domainID;
                PrettyAsset const asset{xrpIssue(), 1'000'000};
                auto const broker = createVaultAndBroker(env, asset, lender, params);
                auto const vault = env.le(keylet::vault(broker.vaultID));
                if (!BEAST_EXPECT(vault))
                    continue;
                BEAST_EXPECT(vault->at(sfBorrowerDomainID) == domainID);

                if (scenario != 0)
                {
                    auto const& credentialIssuer = scenario == 4 ? lender : issuer;
                    auto const credentialType = scenario == 5 ? "OTHER"
                        : scenario == 6                       ? "PISTIS:DEPOSITOR:v1"
                                                              : type;
                    auto credential =
                        credentials::create(borrower, credentialIssuer, credentialType);
                    if (scenario == 2 || scenario == 11)
                        credential[sfExpiration] = env.now().time_since_epoch().count() + 30;
                    env(credential);
                    if (scenario != 1)
                        env(credentials::accept(borrower, credentialIssuer, credentialType));
                    if (scenario == 2)
                    {
                        // Expired too, but its pair is not accepted by the domain:
                        // LoanSet must leave it alone.
                        auto other = credentials::create(borrower, issuer, otherType);
                        other[sfExpiration] = env.now().time_since_epoch().count() + 30;
                        env(other);
                        env(credentials::accept(borrower, issuer, otherType));
                    }
                    env.close();
                    if (scenario == 2 || scenario == 11)
                    {
                        env.close(env.now() + std::chrono::seconds{60});
                        env.close();
                    }
                }
                if (scenario == 6)
                {
                    // This credential really authorizes deposits to the same Vault,
                    // but must not authorize borrowing from it.
                    env(Vault::deposit(
                        {.depositor = borrower, .id = broker.vaultID, .amount = asset(100)}));
                    env.close();
                }
                if (scenario == 8 || scenario == 11)
                {
                    env(credentials::create(borrower, secondIssuer, type));
                    env(credentials::accept(borrower, secondIssuer, type));
                    env.close();
                }
                if (scenario == 9)
                {
                    env(pdomain::deleteTx(issuer.id(), domainID));
                    env.close();
                }

                TER const expected = scenario == 10 ? TER{temMALFORMED}
                    : scenario == 2                 ? TER{tecEXPIRED}
                    : scenario == 9                 ? TER{tecOBJECT_NOT_FOUND}
                    : (scenario == 7 || scenario == 8 || scenario == 11 || scenario == 12)
                    ? TER{tesSUCCESS}
                    : TER{tecNO_PERMISSION};
                auto tx =
                    set(brokerSubmits ? lender : borrower, broker.brokerID, asset(100).value());
                // Valid credential: only the extra VaultID field can fail scenario 10.
                if (scenario == 10)
                    tx[sfVaultID] = to_string(broker.vaultID);
                if (brokerSubmits)
                    tx[sfCounterparty] = borrower.human();
                auto signedTx = env.jt(
                    tx,
                    Sig(sfCounterpartySignature, brokerSubmits ? borrower : lender),
                    Fee(env.current()->fees().base * 5),
                    Ter(expected));
                if (scenario == 10)
                {
                    BEAST_EXPECT(!signedTx.stx);
                    std::string got;
                    try
                    {
                        STTx{jtx::parse(signedTx.jv)};
                    }
                    catch (STObject::FieldErr const& err)
                    {
                        got = err.what();
                    }
                    BEAST_EXPECT(got == "Field 'VaultID' found in disallowed location.");
                }
                if (scenario == 3)
                {
                    // The fully signed transaction must not retain old authorization.
                    env(credentials::deleteCred(issuer, borrower, issuer, type));
                    env.close();
                }
                auto const loanKey = keylet::loan(
                    broker.brokerID,
                    SeqProxy::rawSequence(env.le(broker.brokerKeylet())->at(sfLoanSequence)));
                auto const beforeAvailable =
                    env.le(keylet::vault(broker.vaultID))->at(sfAssetsAvailable);
                env.submit(signedTx);
                env.close();
                auto const created = env.le(loanKey);
                auto const expiredKey = keylet::credential(borrower, issuer, makeSlice(type));
                if (scenario == 2)
                {
                    // The matching expired credential is deleted; the unrelated one stays.
                    BEAST_EXPECT(!env.le(expiredKey));
                    BEAST_EXPECT(
                        env.le(keylet::credential(borrower, issuer, makeSlice(otherType))));
                }
                if (isTesSuccess(expected))
                {
                    if (!BEAST_EXPECT(created))
                        continue;
                    if (scenario == 11)
                        BEAST_EXPECT(!env.le(expiredKey));
                    auto const pairs = env.le(keylet::permissionedDomain(domainID))
                                           ->getFieldArray(sfAcceptedCredentials);
                    auto const expectedIssuer = scenario == 11 ? secondIssuer.id()
                        : scenario == 8                        ? pairs[0].getAccountID(sfIssuer)
                                                               : issuer.id();
                    BEAST_EXPECT(created->at(sfCredentialIssuer) == expectedIssuer);
                    BEAST_EXPECT(
                        created->getFieldVL(sfCredentialType) ==
                        std::vector<std::uint8_t>(type.begin(), type.end()));

                    auto remove = Vault::set({.owner = lender, .id = broker.vaultID});
                    remove[sfBorrowerDomainID] = to_string(uint256{});
                    env(remove, Ter(tecNO_PERMISSION));
                    auto update = Vault::set({.owner = lender, .id = broker.vaultID});
                    update[sfBorrowerDomainID] = to_string(depositorDomainID);
                    env(update, Ter(tecHAS_OBLIGATIONS));

                    if (scenario == 12)
                    {
                        auto const second = createVaultAndBroker(env, asset, lender, params);
                        auto const secondLoan = keylet::loan(
                            second.brokerID,
                            SeqProxy::rawSequence(
                                env.le(second.brokerKeylet())->at(sfLoanSequence)));
                        auto secondTx = set(borrower, second.brokerID, asset(100).value());
                        env(secondTx,
                            Sig(sfCounterpartySignature, lender),
                            Fee(env.current()->fees().base * 5));
                        env.close();
                        auto const secondCreated = env.le(secondLoan);
                        if (BEAST_EXPECT(secondCreated))
                            BEAST_EXPECT(secondCreated->at(sfCredentialIssuer) == issuer.id());
                    }

                    // Revocation is not an authorization requirement for repayment.
                    auto const& revoker = scenario == 11 ? secondIssuer : issuer;
                    env(credentials::deleteCred(revoker, borrower, revoker, type));
                    env.close();
                    // The only scheduled installment requires a regular payment.
                    env(loan::pay(borrower, loanKey.key, asset(100)));
                    env.close();
                    BEAST_EXPECT(env.le(loanKey)->at(sfCredentialIssuer) == expectedIssuer);
                    auto const available = env.le(broker.vaultKeylet())->at(sfAssetsAvailable);
                    env(Vault::withdraw(
                        {.depositor = lender,
                         .id = broker.vaultID,
                         .amount = STAmount{asset.raw(), available}}));
                    env.close();
                    // Even with no shares, the paid Loan is still present.
                    env(update, Ter(tecHAS_OBLIGATIONS));
                    env(loan::del(borrower, loanKey.key));
                    env.close();
                    BEAST_EXPECT(!env.le(loanKey));
                    env(remove, Ter(tecNO_PERMISSION));
                    env(update);
                    env.close();
                    BEAST_EXPECT(
                        env.le(broker.vaultKeylet())->at(sfBorrowerDomainID) == depositorDomainID);
                }
                else
                {
                    BEAST_EXPECT(!created);
                    BEAST_EXPECT(
                        env.le(keylet::vault(broker.vaultID))->at(sfAssetsAvailable) ==
                        beforeAvailable);
                }
            }
        }
    }

    void
    testPistisLegacyLoans()
    {
        using namespace jtx;
        Account const lender{"pistis-legacy-lender"};
        Account const borrower{"pistis-legacy-borrower"};
        for (bool const enabled : {false, true})
        {
            testcase(enabled ? "Pistis legacy loans enabled" : "Pistis legacy loans disabled");
            auto features = all_;
            if (!enabled)
                features = features - featurePistisLending;
            Env env(*this, features);
            env.fund(XRP(10'000'000), lender, borrower);
            env.close();
            PrettyAsset const asset{xrpIssue(), 1'000'000};
            auto const broker = createVaultAndBroker(env, asset, lender);
            auto submit = [&](bool withVaultID, TER expected) {
                auto const sequence = env.le(broker.brokerKeylet())->at(sfLoanSequence);
                auto tx = loan::set(borrower, broker.brokerID, asset(100).value());
                if (withVaultID)
                    tx[sfVaultID] = to_string(broker.vaultID);
                env(tx,
                    Sig(sfCounterpartySignature, lender),
                    Fee(env.current()->fees().base * 5),
                    Ter(expected));
                env.close();
                if (isTesSuccess(expected))
                {
                    auto const loan =
                        env.le(keylet::loan(broker.brokerID, SeqProxy::rawSequence(sequence)));
                    if (BEAST_EXPECT(loan))
                    {
                        BEAST_EXPECT(!loan->isFieldPresent(sfCredentialIssuer));
                        BEAST_EXPECT(!loan->isFieldPresent(sfCredentialType));
                    }
                }
            };
            submit(false, tesSUCCESS);
            // VaultID is not a LoanSet field, with or without the amendment.
            submit(true, temMALFORMED);
        }
    }

    void
    testPistisVaultConfiguration()
    {
        using namespace jtx;
        testcase("Pistis default vote");
        BEAST_EXPECT(
            xrpl::detail::supportedAmendments().at("PistisLending") == VoteBehavior::DefaultYes);
        Account const owner{"pistis-owner"};
        Account const issuer{"pistis-issuer"};
        for (bool const enabled : {false, true})
        {
            testcase(enabled ? "Pistis vault enabled" : "Pistis vault disabled");
            auto features = all_;
            if (!enabled)
                features = features - featurePistisLending;
            Env env(*this, features);
            env.fund(XRP(10'000'000), owner, issuer);
            env.close();
            env(pdomain::setTx(issuer.id(), {{issuer, "PISTIS:CREDIT-ELIG:B:v1"}}));
            auto const domainID = pdomain::getNewDomain(env.meta());
            env.close();
            Vault const vault{env};
            auto [tx, vaultKey] = vault.create({.owner = owner, .asset = xrpIssue()});
            tx[sfBorrowerDomainID] = to_string(uint256{});
            env(tx, Ter(enabled ? TER{temMALFORMED} : TER{temDISABLED}));
            tx[sfBorrowerDomainID] = to_string(uint256{1});
            env(tx, Ter(enabled ? TER{tecOBJECT_NOT_FOUND} : TER{temDISABLED}));
            // Failed tec transactions consume Sequence: rebuild the expected keylet.
            std::tie(tx, vaultKey) = vault.create({.owner = owner, .asset = xrpIssue()});
            tx[sfBorrowerDomainID] = to_string(domainID);
            if (!enabled)
            {
                env(tx, Ter(temDISABLED));
                tx.removeMember(sfBorrowerDomainID.jsonName);
            }
            env(tx);
            env.close();
            auto update = Vault::set({.owner = owner, .id = vaultKey.key});
            update[sfBorrowerDomainID] = to_string(domainID);
            env(update, Ter(enabled ? TER{tesSUCCESS} : TER{temDISABLED}));
            if (!enabled)
                continue;
            env.close();
            env(pdomain::setTx(issuer.id(), {{issuer, "PISTIS:CREDIT-ELIG:B:v2"}}));
            auto const secondDomainID = pdomain::getNewDomain(env.meta());
            env.close();
            auto const domainOf = [&](Keylet const& key) {
                return env.le(key)->at(~sfBorrowerDomainID);
            };
            auto remove = Vault::set({.owner = owner, .id = vaultKey.key});
            remove[sfBorrowerDomainID] = to_string(uint256{});

            env(remove, Ter(tecNO_PERMISSION));
            env.close();
            BEAST_EXPECT(domainOf(vaultKey) == domainID);
            update[sfBorrowerDomainID] = to_string(secondDomainID);
            env(update);
            env.close();
            BEAST_EXPECT(domainOf(vaultKey) == secondDomainID);

            // A Vault created without a policy may get one later; zero is a no-op.
            std::tie(tx, vaultKey) = vault.create({.owner = owner, .asset = xrpIssue()});
            env(tx);
            env.close();
            auto first = Vault::set({.owner = owner, .id = vaultKey.key});
            first[sfBorrowerDomainID] = to_string(uint256{});
            env(first);
            env.close();
            BEAST_EXPECT(!domainOf(vaultKey));
            first[sfBorrowerDomainID] = to_string(domainID);
            env(first);
            env.close();
            BEAST_EXPECT(domainOf(vaultKey) == domainID);
            remove[sfVaultID] = to_string(vaultKey.key);
            env(remove, Ter(tecNO_PERMISSION));

            env(vault.deposit({.depositor = owner, .id = vaultKey.key, .amount = XRP(100)}));
            env.close();
            env(first);
            first[sfBorrowerDomainID] = to_string(secondDomainID);
            env(first, Ter(tecHAS_OBLIGATIONS));
            env(remove, Ter(tecNO_PERMISSION));
            env.close();
            BEAST_EXPECT(domainOf(vaultKey) == domainID);
        }
    }

public:
    void
    run() override
    {
        testPistisVaultConfiguration();
        testPistisLending();
        testPistisLegacyLoans();
        for (auto const& features : jtx::amendmentCombinations(
                 {fixCleanup3_1_3, fixCleanup3_2_0, featureMPTokensV2}, all_))
            testLoanSet(features);

        testLoanSetClosedEnded();
        testFixedPrecisionLoanSet();
        testLoanSetExistingLineAfterIssuerClearsDefaultRipple();
        testLoanSetOriginationFeeTwoMptCreates(all_);
        testLoanSetOriginationFeeTwoMptCreates(all_ - fixCleanup3_4_0);
        testLegacyDebtTotalRoundsAtPreUpdateVaultScale();

        testPrincipalRequestedOutOfRange(all_);
        testPrincipalRequestedOutOfRange(all_ - fixCleanup3_5_0);
    }
};

BEAST_DEFINE_TESTSUITE(LoanSet, tx, xrpl);

}  // namespace xrpl::test
