#include "network_endpoint.hpp"
#include "network_session.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <arpa/inet.h>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
std::string numeric_ip(const QString& input, const char* field, bool discovery = false) {
    auto ip = input.trimmed().toStdString();
    in_addr v4{};
    in6_addr v6{};
    if (!ip.contains('\0')) {
        if (inet_pton(AF_INET, ip.c_str(), &v4) == 1) {
            const auto address = ntohl(v4.s_addr);
            if (!discovery || (address != INADDR_ANY && !IN_MULTICAST(address))) return ip;
        } else if (inet_pton(AF_INET6, ip.c_str(), &v6) == 1 && !IN6_IS_ADDR_V4MAPPED(&v6)) {
            if (!discovery || (!IN6_IS_ADDR_UNSPECIFIED(&v6) && !IN6_IS_ADDR_MULTICAST(&v6))) return ip;
        }
    }
    throw std::invalid_argument(std::string(field) + ": enter a valid numeric IPv4 or IPv6 address.");
}
} // namespace

NetworkEndpointFields::NetworkEndpointFields(const NetworkOptions& options, const std::string& discovery_address,
                                             QPushButton* join, QPushButton* search)
    : address_(new QLineEdit(QString::fromStdString(options.address))), port_(new QSpinBox) {
    auto* form = new QFormLayout(this);
    form->setContentsMargins(0, 0, 0, 0);
    auto* direct = new QHBoxLayout;
    const auto label = options.host ? "Bind IP" : "Host IP";
    address_->setAccessibleName(label);
    direct->addWidget(address_, 1);
    direct->addWidget(new QLabel("Port"));
    port_->setAccessibleName(options.host ? "Host port" : "Join port");
    port_->setRange(options.host ? 0 : 1, 65535);
    if (options.host) port_->setSpecialValueText("Automatic");
    port_->setValue(options.port);
    direct->addWidget(port_);
    if (join) direct->addWidget(join);
    form->addRow(label, direct);
    auto* hint = new QLabel;
    hint->setWordWrap(true);
    form->addRow(hint);

    if (!options.host) {
        hint->setText(search ? "Enter a numeric IP directly, or search on the port above and select a race to fill in its address."
                             : "Enter the host’s numeric IP for direct entry. Discovery uses the same port only when you search.");
        auto* discovery = new QHBoxLayout;
        target_ = new QLineEdit(QString::fromStdString(discovery_address));
        target_->setAccessibleName("Discovery IP");
        discovery->addWidget(target_, 1);
        if (search) discovery->addWidget(search);
        form->addRow("Discovery IP", discovery);
        return;
    }

    hint->setText("127.0.0.1 is local only. For LAN play, bind to your LAN IP or 0.0.0.0 (all IPv4 interfaces).");
    auto* rules = new QHBoxLayout;
    capacity_ = new QSpinBox;
    capacity_->setRange(2, max_race_players);
    capacity_->setValue(options.rules.capacity);
    capacity_->setAccessibleName("Player capacity");
    rules->addWidget(capacity_);
    rules->addWidget(new QLabel("Rounds"));
    rounds_ = new QSpinBox;
    rounds_->setRange(1, 20);
    rounds_->setValue(options.rules.rounds);
    rounds_->setAccessibleName("Rounds");
    rules->addWidget(rounds_);
    form->addRow("Players", rules);

    QStringList addresses;
    for (const auto& ip : options.allowlist) addresses << QString::fromStdString(ip);
    allowlist_ = new QLineEdit(addresses.join(", "));
    allowlist_->setAccessibleName("Private allowlist");
    allowlist_->setPlaceholderText("Optional: exact guest IPs, separated by commas");
    form->addRow("Private race", allowlist_);
    advertise_ = new QCheckBox("Advertise on LAN (public races only)");
    advertise_->setChecked(options.advertise);
    form->addRow("", advertise_);
    const auto update_privacy = [this](const QString& text) {
        const bool restricted = !text.trimmed().isEmpty();
        if (restricted) advertise_->setChecked(false);
        advertise_->setEnabled(!restricted);
    };
    connect(allowlist_, &QLineEdit::textChanged, this, update_privacy);
    update_privacy(allowlist_->text());
}

std::uint16_t NetworkEndpointFields::port() const {
    return static_cast<std::uint16_t>(port_->value());
}

std::string NetworkEndpointFields::discovery_address() const {
    return numeric_ip(target_->text(), "Discovery IP", true);
}

void NetworkEndpointFields::select_host(const QString& address, std::uint16_t port) {
    address_->setText(address);
    port_->setValue(port);
}

void NetworkEndpointFields::apply(NetworkOptions& options) const {
    auto address = numeric_ip(address_->text(), options.host ? "Bind IP" : "Host IP");
    if (options.host) {
        std::vector<std::string> allowlist;
        const auto addresses = allowlist_->text().trimmed();
        if (!addresses.isEmpty()) {
            for (const auto& ip : addresses.split(',')) allowlist.push_back(numeric_ip(ip, "Private allowlist"));
        }
        options.allowlist = std::move(allowlist);
        options.advertise = advertise_->isChecked();
        options.rules.capacity = capacity_->value();
        options.rules.rounds = rounds_->value();
    }
    options.address = std::move(address);
    options.port = port();
}

bool edit_network_endpoint(QWidget* parent, NetworkOptions& options, std::string& discovery_address) {
    QDialog dialog(parent);
    dialog.setWindowTitle(options.host ? "Host connection options" : "Join connection options");
    auto* layout = new QVBoxLayout(&dialog);
    auto* fields = new NetworkEndpointFields(options, discovery_address);
    layout->addWidget(fields);
    auto* status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            std::string target;
            if (!options.host) target = fields->discovery_address();
            fields->apply(options);
            if (!options.host) discovery_address = std::move(target);
            dialog.accept();
        } catch (const std::invalid_argument& error) {
            status->setText(QString::fromUtf8(error.what()));
        }
    });
    dialog.resize(480, dialog.sizeHint().height());
    return dialog.exec() == QDialog::Accepted;
}
} // namespace boarder
