#pragma once
#include <QWidget>
#include <cstdint>
#include <string>

class QCheckBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace boarder {
struct NetworkOptions;

class NetworkEndpointFields final : public QWidget {
public:
    explicit NetworkEndpointFields(const NetworkOptions& options, const std::string& discovery_address = {},
                                   QPushButton* join = nullptr, QPushButton* search = nullptr);
    void apply(NetworkOptions& options) const;
    void select_host(const QString& address, std::uint16_t port);
    std::string discovery_address() const;
    std::uint16_t port() const;
private:
    QLineEdit* address_;
    QSpinBox* port_;
    QSpinBox* capacity_ = nullptr;
    QSpinBox* rounds_ = nullptr;
    QLineEdit* allowlist_ = nullptr;
    QCheckBox* advertise_ = nullptr;
    QLineEdit* target_ = nullptr;
};

bool edit_network_endpoint(QWidget* parent, NetworkOptions& options, std::string& discovery_address);
} // namespace boarder
