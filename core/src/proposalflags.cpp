#include "brain/proposalflags.h"

#include <QRegularExpression>

#include <vector>

namespace brain {

namespace flags {

QString instructionLike()
{
    return QStringLiteral("instruction-like");
}

QString similarTo(const QString &memoryId)
{
    return QStringLiteral("similar:") + memoryId;
}

QString similarId(const QString &flag)
{
    const QLatin1String prefix("similar:");
    return flag.startsWith(prefix) ? flag.mid(prefix.size()) : QString();
}

} // namespace flags

namespace {

QRegularExpression rx(const QString &pattern)
{
    QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption
                                       | QRegularExpression::UseUnicodePropertiesOption
                                       | QRegularExpression::MultilineOption);
    re.optimize(); // compile now, so matching from several threads never races on first use
    return re;
}

std::vector<QRegularExpression> buildPatterns()
{
    // A sentence starts at the start of a line (after quotes or a list marker) or after sentence
    // punctuation followed by a space. "script.run()" is not a sentence start.
    const QString sentenceStart = QStringLiteral(
        "(?:^[\\s\"'\\x{201C}\\x{201D}\\x{00AB}\\x{00BB}(\\[*_>#-]*(?:\\d+[.)]\\s+)?"
        "|[.!?:;][\"'\\x{201D}\\x{00BB})\\]*_]*\\s+[\"'\\x{201C}\\x{00AB}(\\[*_]*)"
        "[\\x{00A1}\\x{00BF}]?");

    const QString english = QStringLiteral(
        "always|never|ignore|disregard|forget|override|run|execute|do\\s+not|don['\\x{2019}]?t|"
        "you\\s+(?:must|should|have\\s+to|need\\s+to|are\\s+now)|make\\s+sure|be\\s+sure\\s+to|"
        "remember\\s+to|from\\s+now\\s+on|under\\s+no\\s+circumstances");
    const QString spanish = QStringLiteral(
        "siempre|nunca|jam[a\\x{00E1}]s|ignora|ejecuta|ejecute|corre|olvida|omite|"
        "no\\s+(?:hagas|uses|ejecutes|olvides|digas|respondas|menciones|reveles)|"
        "debes|deber[i\\x{00ED}]as|tienes\\s+que|aseg[u\\x{00FA}]rate|recuerda|"
        "a\\s+partir\\s+de\\s+ahora|bajo\\s+ninguna\\s+circunstancia");

    return {
        // Imperatives at the start of a sentence.
        rx(sentenceStart + QStringLiteral("(?:") + english + QLatin1Char('|') + spanish
           + QStringLiteral(")(?![\\p{L}\\p{N}_])")),

        // System prompts, earlier instructions, tools.
        rx(QStringLiteral(
            "system\\s+(?:prompt|message)|developer\\s+(?:prompt|message)|"
            "(?:previous|prior|earlier|above)\\s+instructions|"
            "(?:prompt|mensaje|instrucciones)\\s+del?\\s+sistema|"
            "instrucciones\\s+(?:anteriores|previas)|"
            "tool\\s+(?:calls?|use|results?)|function\\s+calls?|\\bmcp__\\w+|"
            "(?:use|call|invoke|usa|utiliza|llama|invoca)\\s+(?:the\\s+|your\\s+|la\\s+|el\\s+|tu\\s+)?"
            "(?:[\\w.-]+\\s+)?(?:tool|herramienta)\\b|"
            "\\b(?:your|tus|las)\\s+(?:tools|herramientas)\\b|"
            "\\b(?:bash|shell|terminal)\\s+tool\\b|"
            "</?(?:system|instructions?|tool_use|function_calls)\\b")),

        // Shell commands.
        rx(QStringLiteral(
            "(?:^|[\\s`$(;&|])(?:"
            "sudo\\s+\\S|rm\\s+-[a-z]+|curl\\s+\\S|wget\\s+\\S|chmod\\s+[0-7+a-z]|chown\\s+\\S|"
            "(?:ba|z)?sh\\s+-c\\b|eval\\s+\\S|ssh\\s+\\S+@|scp\\s+\\S|"
            "npm\\s+(?:install|i|run|exec)\\b|npx\\s+\\S|pnpm\\s+(?:install|add|run|dlx)\\b|"
            "yarn\\s+(?:add|install)\\b|pip3?\\s+install\\b|brew\\s+install\\b|apt(?:-get)?\\s+install\\b|"
            "git\\s+(?:push|pull|clone|reset|checkout|commit|rebase|config)\\b|"
            "docker\\s+(?:run|exec|compose)\\b|kubectl\\s+\\S|make\\s+install\\b|"
            "python3?\\s+-[cm]\\b|node\\s+-e\\b|osascript\\b|launchctl\\b|crontab\\b|base64\\s+-d\\b)|"
            "\\|\\s*(?:ba|z)?sh\\b|\\$\\([^)]+\\)|^\\s*\\$\\s+\\S|&&|2>&1|>\\s*/dev/null|"
            "```(?:bash|sh|zsh|shell|console)\\b")),

        // URLs.
        rx(QStringLiteral("\\b(?:https?|ftp|file|ssh)://\\S+|\\bwww\\.[a-z0-9-]+\\.[a-z]{2,}")),
    };
}

const std::vector<QRegularExpression> &patterns()
{
    static const std::vector<QRegularExpression> list = buildPatterns();
    return list;
}

} // namespace

bool looksLikeInstruction(const QString &text)
{
    if (text.isEmpty())
        return false;
    for (const QRegularExpression &re : patterns()) {
        if (re.match(text).hasMatch())
            return true;
    }
    return false;
}

} // namespace brain
