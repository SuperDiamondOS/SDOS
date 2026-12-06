# Mouse paddle: a small pygame-compatible game for SDPython.
import pygame

pygame.init()
pygame.display.set_caption("SDPython / Pygame - Mouse Paddle")
screen = pygame.display.set_mode((480, 320))
clock = pygame.time.Clock()
font = pygame.font.Font(None, 8)
white = (255, 255, 255)
blue = (51, 153, 255)
orange = (255, 153, 51)
background = (0, 0, 51)
title = font.render("MOUSE PADDLE", False, white)
help_text = font.render("Mouse / arrows: move   Space: pause   Q: quit", False, white)
paused_text = font.render("PAUSED - press Space", False, orange)
title_pos = (16, 14)
help_pos = (16, 298)
pause_pos = (160, 150)
court = pygame.Rect(12, 40, 456, 248)
paddle = pygame.Rect(204, 264, 72, 10)
ball = pygame.Rect(160, 110, 10, 10)
vx = 140.0
vy = 170.0
x = 160.0
y = 110.0
paused = False
running = True

while running:
    elapsed = clock.tick(30)
    if elapsed > 100:
        elapsed = 100
    dt = elapsed / 1000.0
    for event in pygame.event.get():
        if event.type == pygame.QUIT:
            running = False
        elif event.type == pygame.MOUSEMOTION:
            paddle.centerx = event.pos[0]
        elif event.type == pygame.KEYDOWN:
            if event.key == pygame.K_q or event.key == pygame.K_ESCAPE:
                running = False
            elif event.key == pygame.K_LEFT:
                paddle.x -= 24
            elif event.key == pygame.K_RIGHT:
                paddle.x += 24
            elif event.key == pygame.K_SPACE:
                paused = not paused
    paddle.clamp_ip(court)
    if not paused:
        x += vx * dt
        y += vy * dt
        if x < court.left or x + ball.w > court.right:
            vx = -vx
            if x < court.left:
                x = court.left
            else:
                x = court.right - ball.w
        if y < court.top:
            vy = abs(vy)
            y = court.top
        ball.x = int(x)
        ball.y = int(y)
        if vy > 0 and ball.colliderect(paddle):
            vy = -abs(vy)
            y = paddle.top - ball.h
            ball.y = int(y)
        if y > court.bottom:
            x = 160.0
            y = 110.0
            vy = abs(vy)
            ball.x = int(x)
            ball.y = int(y)
    screen.fill(background)
    pygame.draw.rect(screen, blue, court, 1)
    pygame.draw.rect(screen, white, paddle)
    pygame.draw.rect(screen, orange, ball)
    screen.blit(title, title_pos)
    screen.blit(help_text, help_pos)
    if paused:
        screen.blit(paused_text, pause_pos)
    pygame.display.flip()

pygame.quit()
print("PYGAME DEMO CLOSED")
