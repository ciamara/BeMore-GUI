#ifndef GAMEPADHANDLER_H
#define GAMEPADHANDLER_H

// Xbox-style gamepad mapper via SDL2's GameController API

#include <QHash>
#include <QObject>
#include <QTimer>

typedef struct _SDL_GameController SDL_GameController;

class GamepadHandler : public QObject
{
    Q_OBJECT
public:
    explicit GamepadHandler(QObject *parent = nullptr);
    ~GamepadHandler() override;

    bool init(); // false if SDL could not be started

signals:
    void keyPressed(int qtKey); // a Qt::Key_* value
    void guidePressed();
    void closeRequested();      // Back+Start held: force-close the focused program
    void homeRequested();       // Y: like Alt+Esc
    void cycleRequested();      // X: like Alt+Tab
    void closeFocusedRequested(); // both triggers at once: like Alt+F4

private:
    void poll();
    void handleButton(int button, bool down);
    void updateDirection();
    void updateTriggers();

    QTimer pollTimer_, repeatTimer_, comboTimer_;
    QHash<int, SDL_GameController *> pads_; // SDL instance id -> controller

    bool dpadUp_ = false;
    bool dpadDown_ = false;
    bool dpadLeft_ = false;
    bool dpadRight_ = false;

    int stickX_ = 0;
    int stickY_ = 0;
    int held_ = 0; // direction key currently held (0 = none)
    bool heldFromStick_ = false;
    int leftTrigger_ = 0;   // 0..32767
    int rightTrigger_ = 0;
    bool leftDown_ = false;
    bool rightDown_ = false;
    bool triggersComboFired_ = false;
    bool back_ = false;
    bool start_ = false;
};

#endif // GAMEPADHANDLER_H 
