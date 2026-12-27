#include "include/database/ProfilesRepo.h"
#include <QByteArray>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif


namespace Configs {
    namespace {
        constexpr auto kEncryptedOutboundPrefix = "enc:v1:dpapi:";

        bool isEncryptedOutboundJson(const QString& value) {
            return value.startsWith(QString::fromLatin1(kEncryptedOutboundPrefix));
        }

#ifdef Q_OS_WIN
        DATA_BLOB makeBlob(QByteArray& bytes) {
            DATA_BLOB blob;
            blob.cbData = static_cast<DWORD>(bytes.size());
            blob.pbData = reinterpret_cast<BYTE*>(bytes.data());
            return blob;
        }

        DATA_BLOB makeConstBlob(const QByteArray& bytes) {
            DATA_BLOB blob;
            blob.cbData = static_cast<DWORD>(bytes.size());
            blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(bytes.constData()));
            return blob;
        }

        QByteArray profileEncryptionEntropy() {
            return QByteArrayLiteral("AmneThron:local-profile-outbound-json:v1");
        }

        bool encryptLocalProfileJson(const QString& plainText, QString& encryptedText) {
            QByteArray plain = plainText.toUtf8();
            QByteArray entropyBytes = profileEncryptionEntropy();
            DATA_BLOB input = makeBlob(plain);
            DATA_BLOB entropy = makeBlob(entropyBytes);
            DATA_BLOB output{};

            if (!CryptProtectData(&input, L"AmneThron local profile", &entropy, nullptr, nullptr,
                                  CRYPTPROTECT_UI_FORBIDDEN, &output)) {
                return false;
            }

            QByteArray cipher(reinterpret_cast<const char*>(output.pbData), static_cast<int>(output.cbData));
            LocalFree(output.pbData);
            encryptedText = QString::fromLatin1(kEncryptedOutboundPrefix)
                + QString::fromLatin1(cipher.toBase64(QByteArray::OmitTrailingEquals));
            return true;
        }

        bool decryptLocalProfileJson(const QString& encryptedText, QString& plainText) {
            if (!isEncryptedOutboundJson(encryptedText)) {
                plainText = encryptedText;
                return true;
            }

            const QString payload = encryptedText.mid(QString::fromLatin1(kEncryptedOutboundPrefix).size());
            QByteArray cipher = QByteArray::fromBase64(payload.toLatin1(), QByteArray::OmitTrailingEquals);
            if (cipher.isEmpty()) return false;

            QByteArray entropyBytes = profileEncryptionEntropy();
            DATA_BLOB input = makeConstBlob(cipher);
            DATA_BLOB entropy = makeBlob(entropyBytes);
            DATA_BLOB output{};

            if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                                    CRYPTPROTECT_UI_FORBIDDEN, &output)) {
                return false;
            }

            QByteArray plain(reinterpret_cast<const char*>(output.pbData), static_cast<int>(output.cbData));
            LocalFree(output.pbData);
            plainText = QString::fromUtf8(plain);
            return true;
        }
#else
        bool encryptLocalProfileJson(const QString& plainText, QString& encryptedText) {
            encryptedText = plainText;
            return false;
        }

        bool decryptLocalProfileJson(const QString& encryptedText, QString& plainText) {
            plainText = encryptedText;
            return !isEncryptedOutboundJson(encryptedText);
        }
#endif
    }

    bool ProfilesRepo::shouldEncryptOutboundJson(int gid) const {
        bool local = true;
        db.read("SELECT COALESCE(url, '') FROM groups WHERE id = ?", [&local](SQLite::Statement& row) {
            local = QString::fromStdString(row.getColumn(0).getString()).trimmed().isEmpty();
        }, gid);
        return local;
    }

    QString ProfilesRepo::outboundJsonForStorage(int gid, const QString& outboundJson) const {
        if (outboundJson.isEmpty() || isEncryptedOutboundJson(outboundJson)) return outboundJson;
        if (!shouldEncryptOutboundJson(gid)) return outboundJson;

        QString encrypted;
        if (encryptLocalProfileJson(outboundJson, encrypted)) {
            return encrypted;
        }
        return outboundJson;
    }

    QString ProfilesRepo::outboundJsonFromStorage(const QString& storedOutboundJson) const {
        QString decrypted;
        if (decryptLocalProfileJson(storedOutboundJson, decrypted)) {
            return decrypted;
        }
        return storedOutboundJson;
    }

    void ProfilesRepo::NormalizeLocalProfileStorageEncryption() const {
        QList<std::pair<int, QString>> updates;
        {
            db.read(R"(
                SELECT p.id, p.gid, COALESCE(g.url, ''), p.outbound_json
                FROM profiles p
                LEFT JOIN groups g ON g.id = p.gid
            )", [&](SQLite::Statement& row) {
                const int profileId = row.getColumn(0).getInt();
                const bool localProfile = QString::fromStdString(row.getColumn(2).getText()).trimmed().isEmpty();
                const QString storedOutboundJson = QString::fromStdString(row.getColumn(3).getText());
                if (storedOutboundJson.isEmpty()) return;

                const bool encrypted = isEncryptedOutboundJson(storedOutboundJson);
                QString normalizedOutboundJson;
                if (localProfile && !encrypted) {
                    normalizedOutboundJson = outboundJsonForStorage(row.getColumn(1).getInt(), storedOutboundJson);
                } else if (!localProfile && encrypted) {
                    normalizedOutboundJson = outboundJsonFromStorage(storedOutboundJson);
                } else {
                    return;
                }

                if (normalizedOutboundJson.isEmpty() || normalizedOutboundJson == storedOutboundJson) return;
                updates.append({profileId, normalizedOutboundJson});
            });
        }

        for (const auto& [profileId, normalizedOutboundJson] : updates) {
            db.exec(
                "UPDATE profiles SET outbound_json = ?, updated_at = strftime('%s', 'now') WHERE id = ?",
                normalizedOutboundJson.toStdString(),
                profileId);
        }
    }
}
