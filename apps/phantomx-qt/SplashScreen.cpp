#include "SplashScreen.hpp"

#include <QApplication>
#include <QFile>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>

SplashScreen::SplashScreen(QWidget* parent) : QWidget(parent) {
  setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::SplashScreen);
  setAttribute(Qt::WA_TranslucentBackground, false);
  const QStringList candidates = {
      QStringLiteral(":/PhantomXWallet/assets/logo.png"),
      QStringLiteral(":/qt/qml/PhantomXWallet/assets/logo.png"),
      QStringLiteral("apps/phantomx-qt/assets/logo.png"),
  };
  for (const auto& c : candidates) {
    QPixmap px(c);
    if (!px.isNull()) { logo_ = px; break; }
  }
  QSize target(720, 420);
  if (!logo_.isNull()) {
    target = logo_.size().scaled(960, 540, Qt::KeepAspectRatio);
  }
  setFixedSize(target);
  if (auto* screen = QGuiApplication::primaryScreen()) {
    const auto geo = screen->availableGeometry();
    move(geo.center() - rect().center());
  }
  timer_ = new QTimer(this);
  timer_->setInterval(350);
  connect(timer_, &QTimer::timeout, this, [this]() { dotCount_ = (dotCount_ + 1) % 4; update(); });
  timer_->start();
}

void SplashScreen::finish(QWidget* mainWindow) {
  if (timer_) timer_->stop();
  if (mainWindow) mainWindow->show();
  close();
}

void SplashScreen::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);

  if (!logo_.isNull()) {
    const QPixmap scaled = logo_.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    const int x = (scaled.width() - width()) / 2;
    const int y = (scaled.height() - height()) / 2;
    p.drawPixmap(0, 0, scaled, x, y, width(), height());
  } else {
    p.fillRect(rect(), QColor("#1b1b1b"));
    p.setPen(QPen(QColor("#2a2a2a"), 1));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
    const QRectF markRect(width() / 2.0 - 34, height() / 2.0 - 70, 68, 68);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#F26822"));
    p.drawRoundedRect(markRect, 14, 14);
    p.setPen(QPen(QColor("#ffffff"), 6, Qt::SolidLine, Qt::RoundCap));
    const QRectF xr = markRect.adjusted(18, 18, -18, -18);
    p.drawLine(xr.topLeft(), xr.bottomRight());
    p.drawLine(xr.topRight(), xr.bottomLeft());
    QFont titleFont(font());
    titleFont.setPixelSize(30);
    titleFont.setBold(true);
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 2);
    p.setFont(titleFont);
    p.setPen(QColor("#f2f2f2"));
    p.drawText(QRect(0, height() / 2 + 20, width(), 40), Qt::AlignCenter, "PHANTOMX");
  }

  const int overlayHeight = 72;
  QLinearGradient overlay(0, height() - overlayHeight, 0, height());
  overlay.setColorAt(0.0, QColor(0, 0, 0, 0));
  overlay.setColorAt(1.0, QColor(0, 0, 0, 150));
  p.fillRect(QRect(0, height() - overlayHeight, width(), overlayHeight), overlay);

  QString dots = QString(".").repeated(dotCount_);
  QFont loadFont(font());
  loadFont.setPixelSize(13);
  loadFont.setWeight(QFont::DemiBold);
  p.setFont(loadFont);
  p.setPen(QColor("#F26822"));
  p.drawText(QRect(0, height() - 42, width(), 24), Qt::AlignCenter, QString("Loading%1").arg(dots));
}
