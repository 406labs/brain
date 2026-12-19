// The secret filter: a table of things it must refuse and things it must let through.
//
// The fake credentials are assembled from pieces at run time, so this file never contains a
// string that a secret scanner (or the filter itself) would recognise.
#include "testsupport.h"

#include <brain/secretfilter.h>

#include <QRandomGenerator>

using namespace brain;

namespace {

QString join(std::initializer_list<const char *> parts)
{
    QString out;
    for (const char *part : parts)
        out += QString::fromUtf8(part);
    return out;
}

// Deterministic "random" text over an alphabet.
QString randomOver(const char *alphabet, int length, quint32 seed)
{
    QRandomGenerator rng(seed);
    const QByteArray letters(alphabet);
    QString out;
    for (int i = 0; i < length; ++i)
        out += QLatin1Char(letters.at(rng.bounded(int(letters.size()))));
    return out;
}

const char kBase62[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const char kBase32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

} // namespace

class SecretFilterTest : public QObject
{
    Q_OBJECT

private slots:
    void refuses_data();
    void refuses();
    void allows_data();
    void allows();
    void reasonNamesTheKindAndNeverTheSecret();
    void randomTokensAreMostlyCaught();
    void emptyTextIsFine();
};

void SecretFilterTest::refuses_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("kind");

    const QString alnum36 = QStringLiteral("a1B2c3D4e5F6g7H8i9J0k1L2m3N4o5P6q7R8");

    QTest::newRow("slack bot") << join({"the bot uses xox", "b-1234567890-0987654321-AbCdEfGhIjKlMnOpQrStUvWx"})
                               << "Slack token";
    QTest::newRow("slack user") << join({"xox", "p-12345-67890-abcdef"}) << "Slack token";
    QTest::newRow("github classic") << (join({"token gh", "p_"}) + alnum36) << "GitHub token";
    QTest::newRow("github oauth") << (join({"gh", "o_"}) + alnum36) << "GitHub token";
    QTest::newRow("github user") << (join({"gh", "u_"}) + alnum36) << "GitHub token";
    QTest::newRow("github server") << (join({"gh", "s_"}) + alnum36) << "GitHub token";
    QTest::newRow("github fine-grained") << (join({"github", "_pat_"}) + QStringLiteral("11ABCDEFG0abcdefghijkl_") + alnum36)
                                         << "GitHub token";
    QTest::newRow("aws key id") << join({"key id AKIA", "IOSFODNN7EXAMPLE in the profile"}) << "AWS access key id";
    QTest::newRow("aws temporary key id") << join({"ASIA", "Y34FZKBOKMUTVV7A"}) << "AWS access key id";
    QTest::newRow("aws secret") << join({"aws_secret_access_key = wJalrXUtnFEMI/K7MDENG/", "bPxRfiCYEXAMPLEKEY"})
                                << "AWS secret access key";
    QTest::newRow("aws secret env") << join({"AWS_SECRET_ACCESS_KEY=", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYzzzzzzKEY"})
                                    << "AWS secret access key";
    QTest::newRow("anthropic") << (join({"sk", "-ant-", "api03-"}) + alnum36) << "Anthropic API key";
    QTest::newRow("openai") << (join({"sk", "-"}) + alnum36 + alnum36.left(12)) << "OpenAI API key";
    QTest::newRow("openai project") << (join({"sk", "-proj-"}) + alnum36) << "OpenAI API key";
    QTest::newRow("google") << join({"AIza", "SyA1b2C3d4E5f6G7h8I9j0K1l2M3n4O5p6Q"}) << "Google API key";
    QTest::newRow("jwt") << join({"eyJ", "hbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9", ".eyJ",
                                  "zdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4ifQ", ".SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV"})
                         << "JSON Web Token";
    QTest::newRow("pem rsa") << join({"-----BEGIN RSA ", "PRIVATE KEY-----\nMIIEow...\n-----END RSA PRIVATE KEY-----"})
                             << "private key block";
    QTest::newRow("pem pkcs8") << join({"-----BEGIN ", "PRIVATE KEY-----"}) << "private key block";
    QTest::newRow("pem openssh") << join({"-----BEGIN OPENSSH ", "PRIVATE KEY-----"}) << "private key block";
    QTest::newRow("pgp") << join({"-----BEGIN PGP ", "PRIVATE KEY BLOCK-----"}) << "private key block";

    QTest::newRow("password=") << join({"the staging login is admin, pass", "word=hunter2!x"})
                               << "password or token assignment";
    QTest::newRow("PASSWORD env") << join({"DB_PASS", "WORD=Tr0ub4dor&3"}) << "password or token assignment";
    QTest::newRow("token=") << join({"export API_TO", "KEN=abc123def456"}) << "password or token assignment";
    QTest::newRow("secret=") << join({"client_sec", "ret = \"q9w8e7r6t5\""}) << "password or token assignment";
    QTest::newRow("json password") << join({"{\"pass", "word\": \"s3cretValue99\"}"}) << "password or token assignment";
    QTest::newRow("yaml token") << join({"to", "ken: 9f8e7d6c5b4a3210zz"}) << "password or token assignment";
    QTest::newRow("api key") << join({"api_", "key=0a1b2c3d4e5f"}) << "password or token assignment";
    QTest::newRow("contraseña") << join({"la contrase", "ña=Zaragoza2026!"}) << "password or token assignment";
    QTest::newRow("url token") << join({"https://example.com/hook?to", "ken=abc123def456ghi"})
                               << "password or token assignment";

    QTest::newRow("url credentials") << join({"postgres://carlos:", "s3cret@db.internal:5432/app"})
                                     << "URL with embedded credentials";
    QTest::newRow("https credentials") << join({"clone https://carlos:", "abc123@git.example.com/repo.git"})
                                       << "URL with embedded credentials";

    QTest::newRow("random base62") << (QStringLiteral("the key is ") + randomOver(kBase62, 40, 7)) << "long random token";
    QTest::newRow("random base64") << randomOver(kBase64, 44, 11) << "long random token";
    QTest::newRow("random base32") << randomOver(kBase32, 40, 13) << "long random token";
}

void SecretFilterTest::refuses()
{
    QFETCH(QString, text);
    QFETCH(QString, kind);
    const SecretCheck check = SecretFilter::check(text);
    QVERIFY2(!check.ok, "this text should have been refused");
    QCOMPARE(check.kind, kind);
}

void SecretFilterTest::allows_data()
{
    QTest::addColumn<QString>("text");

    QTest::newRow("prose") << "Carlos prefers short commit messages written in the imperative mood.";
    QTest::newRow("spanish prose")
        << "La póliza del coche vence en marzo; la aseguradora llama siempre dos semanas antes para renovarla.";
    QTest::newRow("spanish password talk")
        << "La contraseña del wifi la guarda Marta en el gestor de contraseñas, no está apuntada en ningún sitio.";
    QTest::newRow("password talk") << "The password: ask Ana, she keeps it in the password manager.";
    QTest::newRow("secret prose") << "The secret: consistency beats intensity.";
    QTest::newRow("token prose") << "The token is stored in the keychain, never in the repository.";
    QTest::newRow("token colon prose") << "token: obtained from the admin console after logging in";
    QTest::newRow("tokenizer") << "tokenizer: unicode61 with remove_diacritics 2";
    QTest::newRow("max tokens") << "max_tokens: 20000 and the per-session token budget = 3000";
    QTest::newRow("placeholder env") << "Set password=$DB_PASSWORD and token=${API_TOKEN} in the .env file.";
    QTest::newRow("placeholder angle") << "Use token=<your-token> when calling the API.";
    QTest::newRow("placeholder example") << "api_key=your_api_key_here";
    QTest::newRow("placeholder stars") << "password=******** (hidden in the UI)";
    QTest::newRow("code reference") << "password = os.environ[\"DB_PASSWORD\"]";
    QTest::newRow("password required") << "password: required, at least 12 characters";

    QTest::newRow("uuid") << "Session 123e4567-e89b-12d3-a456-426614174000 was the one with the bug.";
    QTest::newRow("uuid upper") << "Device 6F9619FF-8B86-D011-B42D-00C04FC964FF is the office printer.";
    QTest::newRow("git sha") << "Fixed in commit 9fceb02d0ae598e95dc970b74767f19372d61af8 on main.";
    QTest::newRow("short sha") << "See abf27c0 for the plan.";
    QTest::newRow("sha256") << "Checksum c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782 matches.";
    QTest::newRow("memory ids") << "m_abcd2345 supersedes m_wxyz6723; proposal p_qrst2345 is still pending.";
    QTest::newRow("id list") << "m_abcd2345,m_efgh6723,m_ijkl2345,m_mnop7654,m_qrst2345";

    QTest::newRow("url") << "The spec is at https://example.com/docs/phase-1-spec.md#store";
    QTest::newRow("url with query") << "Search link: https://example.com/search?q=brain+memory&page=2&sort=date";
    QTest::newRow("url with long id")
        << "Notes: https://docs.example.com/document/d/1AbCdEfGhIjKlMnOpQrStUvWxYz0123456789abcdEFGH/edit";
    QTest::newRow("url with port") << "The dev server runs at http://localhost:5173/app";
    QTest::newRow("ssh remote") << "The remote is git@github.com:example/brain.git";
    QTest::newRow("email") << "Write to ana.garcia@example.com about the invoice.";

    QTest::newRow("path") << "Reports go to docs/spike/2026-12-18-codex-sandbox-results.md in the repo.";
    QTest::newRow("long path") << "/Users/someone/Developer/work/selector2/src/components/checkout/PaymentForm.tsx";
    QTest::newRow("camel case") << "The class AbstractSingletonProxyFactoryBean2Generator is the entry point.";
    QTest::newRow("kebab") << "Branch feature/PIVN-899-add-oauth2-login-flow-for-mobile is ready for review.";
    QTest::newRow("dated file") << "sqlite-amalgamation-3550000-with-fts5-enabled-build";
    QTest::newRow("timestamp") << "Backup brain-2026-12-18T14-03-22Z.db was verified.";
    QTest::newRow("identifiers") << "PIVN-899, C++, a.b/c and ISO-8601 are all plain identifiers.";
    QTest::newRow("phone and iban shape") << "Call +34 600 123 456; the account ends in 4321.";
    QTest::newRow("long word") << "Supercalifragilisticoespialidosamente es una palabra larga.";
    QTest::newRow("sk prose") << "The sk-learn-style API is what the team is used to.";
    QTest::newRow("key talk") << "Rotate the AWS access key every 90 days; the key id starts with the usual prefix.";
}

void SecretFilterTest::allows()
{
    QFETCH(QString, text);
    const SecretCheck check = SecretFilter::check(text);
    QVERIFY2(check.ok, qPrintable(QStringLiteral("wrongly refused as: ") + check.kind));
    QVERIFY(check.reason().isEmpty());
}

void SecretFilterTest::reasonNamesTheKindAndNeverTheSecret()
{
    const QString secret = join({"gh", "p_"}) + QStringLiteral("a1B2c3D4e5F6g7H8i9J0k1L2m3N4o5P6q7R8");
    const SecretCheck check = SecretFilter::check(QStringLiteral("deploy with ") + secret);
    QVERIFY(!check.ok);
    QVERIFY(!check);
    QVERIFY2(check.reason().contains(QStringLiteral("GitHub token")), qPrintable(check.reason()));
    QVERIFY(!check.reason().contains(secret));
    QVERIFY(!check.reason().contains(secret.right(12)));
    QVERIFY(!check.kind.contains(secret.mid(4, 8)));
}

void SecretFilterTest::randomTokensAreMostlyCaught()
{
    // The entropy rule is a heuristic. This pins its hit rate on fixed seeds so a change to the
    // thresholds that guts it is noticed; it is not a promise about any single token.
    int caught = 0;
    const int total = 300;
    for (int i = 0; i < total; ++i) {
        const char *alphabet = i % 3 == 0 ? kBase62 : i % 3 == 1 ? kBase64 : kBase32;
        const QString token = randomOver(alphabet, 32 + (i % 4) * 8, 1000 + quint32(i));
        if (!SecretFilter::check(token).ok)
            ++caught;
    }
    QVERIFY2(caught >= total * 90 / 100, qPrintable(QStringLiteral("caught %1 of %2").arg(caught).arg(total)));
}

void SecretFilterTest::emptyTextIsFine()
{
    QVERIFY(SecretFilter::check(QString()).ok);
    QVERIFY(SecretFilter::check(QStringLiteral("   \n\t ")).ok);
}

QTEST_GUILESS_MAIN(SecretFilterTest)
#include "tst_secretfilter.moc"
